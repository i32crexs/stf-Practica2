/******************************************************************************
* FILENAME : flashlog.c
*
* DESCRIPTION : Log circular tolerante a fallos sobre flash. Ver flashlog.h.
*
* Sistemas Tolerantes a Fallos - Universidad de Cordoba
******************************************************************************/
#include <string.h>
#include "flashlog.h"
#include "crc32.h"

/* Estado de un hueco (slot) de 32 bytes del anillo, segun lo que contiene. */
typedef enum { SLOT_EMPTY, SLOT_VALID, SLOT_CORRUPT, SLOT_IOERR } slot_state_t;

/* CRC-32 del registro: cubre todo salvo el propio campo crc (los ultimos 4 bytes).
 * Es la defensa contra escrituras interrumpidas por un corte de luz y contra bit-rot. */
static uint32_t rec_crc(const log_record_t *r)
{
    return crc32_calc(r, FL_REC_SIZE - 4u);
}

/* Lee un slot y lo clasifica:
 *   EMPTY   -> todo 0xFF (borrado, nunca escrito)
 *   VALID   -> CRC correcto
 *   CORRUPT -> no vacio pero CRC incorrecto (escritura interrumpida / bit-rot) */
static slot_state_t read_slot(flashlog_t *fl, uint32_t slot, log_record_t *r)
{
    if (fl->hal.read(fl->hal.ctx, slot * FL_REC_SIZE, r, FL_REC_SIZE) != 0)
        return SLOT_IOERR;

    const uint8_t *p = (const uint8_t *)r;
    bool empty = true;
    for (uint32_t i = 0; i < FL_REC_SIZE; i++)
        if (p[i] != 0xFF) { empty = false; break; }
    if (empty)
        return SLOT_EMPTY;

    if (r->crc == rec_crc(r) && r->seq != 0u && r->seq != 0xFFFFFFFFu)
        return SLOT_VALID;
    return SLOT_CORRUPT;
}

/* Siguiente hueco del anillo (vuelve al primero al llegar al final). */
static uint32_t next_slot(const flashlog_t *fl, uint32_t s)
{
    return (s + 1u) % fl->nslots;
}

/* Guarda los metadatos en la memoria no volatil (NVS en el ESP32): la reserva
 * de numeros de secuencia, el ultimo ACK confirmado y el contador de arranques.
 * Sobreviven a los reinicios y permiten que la numeracion no se repita nunca. */
static int meta_save(flashlog_t *fl)
{
    fl_meta_t m = { fl->reserved, fl->acked, fl->boot };
    return fl->hal.meta_store(fl->hal.ctx, &m);
}

/* ------------------------------------------------------------------------- */
/* Abre el log tras un arranque (o un corte de luz): valida los parametros de la
 * particion, lee los metadatos, recorre todo el anillo para recuperar la cabeza
 * (head) y cuenta los registros aun sin confirmar (pending). Los registros con
 * CRC incorrecto se ignoran y se cuentan como corruptos. */
int flashlog_init(flashlog_t *fl, const flash_hal_t *hal)
{
    if (!fl || !hal || !hal->read || !hal->write || !hal->erase ||
        !hal->meta_load || !hal->meta_store)
        return FL_ERR_PARAM;
    if (hal->sector == 0 || hal->sector % FL_REC_SIZE || hal->size % hal->sector)
        return FL_ERR_PARAM;

    memset(fl, 0, sizeof(*fl));
    fl->hal      = *hal;
    fl->nslots   = hal->size / FL_REC_SIZE;
    fl->sps      = hal->sector / FL_REC_SIZE;
    fl->nsectors = hal->size / hal->sector;
    if (fl->nsectors < 2)
        return FL_ERR_PARAM;

    fl_meta_t meta = { 0, 0, 0 };
    if (hal->meta_load(hal->ctx, &meta) != 0)
        memset(&meta, 0, sizeof(meta));      /* primer arranque o NVS vacia */

    fl->boot  = meta.boot + 1u;
    fl->acked = meta.acked;

    /* 1) Escaneo completo: localiza el registro valido con mayor seq. */
    uint32_t max_seq = 0, max_slot = 0;
    bool any = false;
    log_record_t r;
    for (uint32_t s = 0; s < fl->nslots; s++)
    {
        slot_state_t st = read_slot(fl, s, &r);
        if (st == SLOT_IOERR)
            return FL_ERR_IO;
        if (st == SLOT_CORRUPT)
            fl->st_corrupt++;
        if (st == SLOT_VALID)
        {
            fl->st_recovered++;
            if (!any || r.seq > max_seq) { max_seq = r.seq; max_slot = s; any = true; }
        }
    }

    fl->head = any ? next_slot(fl, max_slot) : 0u;

    /* 2) Numero de secuencia: nunca se reutiliza ninguno ya reservado/visto. */
    uint32_t ns = 1u;
    if (meta.reserved > ns)   ns = meta.reserved;
    if (any && max_seq + 1u > ns) ns = max_seq + 1u;
    if (meta.acked + 1u > ns) ns = meta.acked + 1u;
    fl->next_seq = ns;
    fl->reserved = ns + FL_SEQ_BLOCK;

    /* 3) Pendientes: se recorre el anillo en orden cronologico, empezando por
     *    el sector siguiente al de la cabeza (el mas antiguo). */
    uint32_t start = ((fl->head / fl->sps + 1u) % fl->nsectors) * fl->sps;
    fl->pending = 0;
    fl->rd = fl->head;
    for (uint32_t n = 0; n < fl->nslots; n++)
    {
        uint32_t s = (start + n) % fl->nslots;
        if (read_slot(fl, s, &r) == SLOT_VALID && r.seq > fl->acked)
        {
            if (fl->pending == 0) fl->rd = s;
            fl->pending++;
        }
    }

    if (meta_save(fl) != 0)
        return FL_ERR_IO;
    return FL_OK;
}

/* ------------------------------------------------------------------------- */
/* Entrega el siguiente numero de secuencia. Los numeros se reservan por bloques
 * (FL_SEQ_BLOCK): solo se escribe en NVS cuando se agota el bloque, no en cada
 * registro, lo que reduce el desgaste. Si hay un reinicio se salta al final del
 * bloque reservado, de modo que nunca se reutiliza un numero ya emitido. */
uint32_t flashlog_alloc_seq(flashlog_t *fl)
{
    if (fl->next_seq >= fl->reserved)
    {
        fl->reserved = fl->next_seq + FL_SEQ_BLOCK;
        (void)meta_save(fl);
    }
    return fl->next_seq++;
}

/* ------------------------------------------------------------------------- */
/* Un sector esta "en blanco" si todos sus huecos estan vacios (0xFF). Solo se
 * puede escribir sobre flash borrada, por eso se comprueba antes de reutilizarlo. */
static bool sector_blank(flashlog_t *fl, uint32_t sector)
{
    log_record_t r;
    for (uint32_t i = 0; i < fl->sps; i++)
    {
        slot_state_t st = read_slot(fl, sector * fl->sps + i, &r);
        if (st != SLOT_EMPTY)
            return false;
    }
    return true;
}

/* Borra un sector reutilizable. Cuenta los registros pendientes que se
 * destruyen (politica drop-oldest) y recoloca el cursor de lectura. */
static int erase_sector(flashlog_t *fl, uint32_t sector)
{
    log_record_t r;
    uint32_t lost = 0;
    bool rd_inside = false;

    for (uint32_t i = 0; i < fl->sps; i++)
    {
        uint32_t s = sector * fl->sps + i;
        if (s == fl->rd && fl->pending) rd_inside = true;
        if (read_slot(fl, s, &r) == SLOT_VALID && r.seq > fl->acked)
            lost++;
    }

    if (fl->hal.erase(fl->hal.ctx, sector * fl->hal.sector, fl->hal.sector) != 0)
        return FL_ERR_IO;

    fl->st_erased++;
    if (lost)
    {
        fl->st_dropped += lost;
        fl->dropped_unreported += lost;
        fl->pending = (lost > fl->pending) ? 0 : fl->pending - lost;
    }
    if (rd_inside)
        fl->rd = ((sector + 1u) % fl->nsectors) * fl->sps;
    if (fl->pending == 0)
        fl->rd = fl->head;
    return FL_OK;
}

/* Deja 'head' apuntando a un slot escribible (vacio). */
static int prepare_head(flashlog_t *fl)
{
    log_record_t r;
    for (uint32_t guard = 0; guard <= fl->nslots; guard++)
    {
        if (fl->head % fl->sps == 0)
        {
            uint32_t sector = fl->head / fl->sps;
            if (!sector_blank(fl, sector))
            {
                int rc = erase_sector(fl, sector);
                if (rc) return rc;
            }
            return FL_OK;
        }
        slot_state_t st = read_slot(fl, fl->head, &r);
        if (st == SLOT_EMPTY)  return FL_OK;
        if (st == SLOT_IOERR)  return FL_ERR_IO;
        fl->head = next_slot(fl, fl->head);     /* slot sucio (escritura rota): se salta */
        fl->st_corrupt++;
    }
    return FL_ERR_IO;
}

/* Anade un registro al final del anillo. Cada escritura se verifica leyendo de
 * vuelta el hueco; si falla, ese hueco se da por malo y se reintenta en el
 * siguiente (hasta 4 veces). Asi un fallo puntual de la flash no pierde datos. */
int flashlog_append(flashlog_t *fl, const log_record_t *in)
{
    log_record_t w = *in;
    memset(w.rsv, 0, sizeof(w.rsv));
    w.crc = rec_crc(&w);

    for (int attempt = 0; attempt < 4; attempt++)
    {
        int rc = prepare_head(fl);
        if (rc) return rc;

        uint32_t slot = fl->head;
        log_record_t chk;
        int wr = fl->hal.write(fl->hal.ctx, slot * FL_REC_SIZE, &w, FL_REC_SIZE);
        int rd = fl->hal.read(fl->hal.ctx, slot * FL_REC_SIZE, &chk, FL_REC_SIZE);

        if (wr == 0 && rd == 0 && memcmp(&w, &chk, FL_REC_SIZE) == 0)
        {
            if (fl->pending == 0)
                fl->rd = slot;
            fl->head = next_slot(fl, slot);
            fl->pending++;
            fl->st_appended++;
            return FL_OK;
        }
        /* verificacion fallida: se marca el slot como malo y se reintenta en el siguiente */
        fl->st_write_err++;
        fl->head = next_slot(fl, slot);
    }
    return FL_ERR_IO;
}

/* ------------------------------------------------------------------------- */
/* Devuelve (sin consumirlo) el primer registro pendiente con seq mayor que
 * after_seq. Sirve para vaciar la flash en orden: el motor de reenvio pide el
 * siguiente registro y solo lo da por entregado cuando llega su ACK. */
int flashlog_peek_after(flashlog_t *fl, uint32_t after_seq, log_record_t *out)
{
    if (!fl->pending)
        return 0;

    uint32_t slot = fl->rd;
    for (uint32_t n = 0; n < fl->nslots && slot != fl->head; n++)
    {
        log_record_t r;
        if (read_slot(fl, slot, &r) == SLOT_VALID && r.seq > fl->acked && r.seq > after_seq)
        {
            *out = r;
            return 1;
        }
        slot = next_slot(fl, slot);
    }
    return 0;
}

/* Marca como entregados (confirmados por el receptor) todos los registros hasta
 * seq y avanza el cursor de lectura. El valor se persiste con flashlog_commit();
 * tras un reinicio, solo se reenvia lo que sigue pendiente (checkpoint). */
void flashlog_ack(flashlog_t *fl, uint32_t seq)
{
    if (seq >= fl->next_seq)           /* nunca se confirma algo que no existe */
        seq = fl->next_seq - 1u;
    if (seq > fl->acked)
        fl->acked = seq;

    while (fl->pending)
    {
        if (fl->rd == fl->head) { fl->pending = 0; break; }

        log_record_t r;
        slot_state_t st = read_slot(fl, fl->rd, &r);
        if (st == SLOT_VALID)
        {
            if (r.seq > fl->acked) break;
            fl->pending--;
        }
        fl->rd = next_slot(fl, fl->rd);
    }
    if (fl->pending == 0)
        fl->rd = fl->head;
}

/* Persiste en NVS el ultimo ACK y la reserva de secuencias (punto de control). */
int flashlog_commit(flashlog_t *fl)
{
    return meta_save(fl);
}

/* Devuelve y pone a cero cuantos registros se perdieron por flash llena desde la
 * ultima consulta, para informar de ellos con un evento OVERFLOW. */
uint32_t flashlog_take_dropped(flashlog_t *fl)
{
    uint32_t d = fl->dropped_unreported;
    fl->dropped_unreported = 0;
    return d;
}

/* Adelanta la numeracion hasta min_next como minimo. Se usa cuando el receptor
 * declara en READY que ya tiene una secuencia mayor que la del dispositivo. */
void flashlog_bump_seq(flashlog_t *fl, uint32_t min_next)
{
    if (min_next > fl->next_seq)
    {
        fl->next_seq = min_next;
        if (fl->next_seq >= fl->reserved)
        {
            fl->reserved = fl->next_seq + FL_SEQ_BLOCK;
            (void)meta_save(fl);
        }
    }
}
