/******************************************************************************
* FILENAME : test_core.c
*
* DESCRIPTION : Pruebas unitarias del nucleo portable (crc32, protocolo,
*               flashlog y motor store&forward) ejecutadas en el PC con gcc.
*               Se usa una flash simulada con inyeccion de fallos y un enlace
*               simulado (cae, vuelve, pierde ACK, corrompe tramas).
*
*   Compilar y ejecutar:  host\build.bat test
******************************************************************************/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crc32.h"
#include "protocol.h"
#include "flashlog.h"
#include "fwd.h"
#include "hal_file.h"

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (cond) { g_pass++; printf("  [ OK ] "); }                  \
        else      { g_fail++; printf("  [FAIL] "); }                  \
        printf(__VA_ARGS__); printf("\n");                            \
    } while (0)

/* Cada prueba imprime [ OK ] o [FAIL]; al final se muestra el total de comprobaciones. */
#define SECTION(t) printf("\n== %s\n", t)

#define SECTOR 4096u

/* Crea un registro de prueba con la siguiente secuencia del log. */
static log_record_t mk(flashlog_t *fl, uint8_t type, int16_t v)
{
    log_record_t r;
    memset(&r, 0, sizeof(r));
    r.seq = flashlog_alloc_seq(fl);
    r.boot = fl->boot;
    r.ts_ms = r.seq * 100u;
    r.type = type;
    r.value = v;
    return r;
}

/* ------------------------------------------------------------------ CRC */
static void test_crc_protocol(void)
{
    SECTION("CRC-32 y protocolo");
    CHECK(crc32_calc("123456789", 9) == 0xCBF43926u, "CRC-32 del vector estandar \"123456789\" = 0xCBF43926");

    log_record_t r; memset(&r, 0, sizeof(r));
    r.seq = 17; r.boot = 3; r.ts_ms = 12345; r.type = EVT_TEMP; r.src = 1; r.value = -1250; r.aux = -7;
    char line[128];
    int n = proto_encode_log(line, sizeof(line), &r);
    printf("         trama: %.*s", n, line);
    proto_msg_t m;
    CHECK(proto_parse(line, &m) == 0 && m.type == P_LOG, "LOG se codifica y se decodifica");
    CHECK(m.v[0] == 17 && m.v[1] == 3 && m.v[2] == 12345 && m.v[3] == EVT_TEMP && m.v[5] == -1250 && m.v[6] == -7,
          "campos con signo conservados (valor=-1250, aux=-7)");

    line[10] ^= 0x01;
    CHECK(proto_parse(line, &m) == -2, "un bit alterado en la trama se detecta (CRC)");
    CHECK(proto_parse("ACK,5", &m) == -1, "trama sin CRC se rechaza");

    proto_encode_u32(line, sizeof(line), "ACK", 99);
    CHECK(proto_parse(line, &m) == 0 && m.type == P_ACK && m.v[0] == 99, "ACK,99 correcto");
    proto_encode_hello(line, sizeof(line), "esp32-stf", 4, 1000, 21, 5);
    CHECK(proto_parse(line, &m) == 0 && m.type == P_HELLO && !strcmp(m.id, "esp32-stf") && m.v[2] == 21, "HELLO con id y next_seq");
}

/* ------------------------------------------------------------- flashlog */
/* Escritura, lectura y confirmacion (ACK) de registros en el log circular. */
static void test_flashlog_basic(void)
{
    SECTION("flashlog: escritura, lectura y confirmacion");
    hal_file_t h; hal_file_open(&h, "", 4 * SECTOR, SECTOR);
    flash_hal_t hal = hal_file_make(&h);
    flashlog_t fl;
    CHECK(flashlog_init(&fl, &hal) == FL_OK, "init sobre flash virgen (4 sectores, %u slots)", (unsigned)fl.nslots);

    for (int i = 0; i < 10; i++) { log_record_t r = mk(&fl, EVT_TEMP, 2000 + i); flashlog_append(&fl, &r); }
    CHECK(flashlog_pending(&fl) == 10, "10 registros pendientes");

    log_record_t r;
    CHECK(flashlog_peek_after(&fl, 0, &r) == 1 && r.seq == 1, "primer pendiente = seq 1");
    CHECK(flashlog_peek_after(&fl, 3, &r) == 1 && r.seq == 4, "primer pendiente con seq > 3 = seq 4");
    flashlog_ack(&fl, 6);
    CHECK(flashlog_pending(&fl) == 4, "tras ACK(6) quedan 4 pendientes");
    CHECK(flashlog_peek_after(&fl, 0, &r) == 1 && r.seq == 7, "el siguiente pendiente es seq 7");
    flashlog_ack(&fl, 1000);
    CHECK(flashlog_pending(&fl) == 0 && fl.acked == 10, "un ACK adelantado se recorta a la ultima seq real (10)");
    hal_file_close(&h);
}

/* Recuperacion tras reinicio, corte de energia a mitad de escritura y bit alterado:
 * los registros danados se descartan y los validos se conservan. */
static void test_flashlog_recovery(void)
{
    SECTION("flashlog: recuperacion tras reinicio y corte de luz");
    hal_file_t h; hal_file_open(&h, "", 4 * SECTOR, SECTOR);
    flash_hal_t hal = hal_file_make(&h);
    flashlog_t fl;
    flashlog_init(&fl, &hal);

    for (int i = 0; i < 20; i++) { log_record_t r = mk(&fl, EVT_TEMP, i); flashlog_append(&fl, &r); }
    flashlog_ack(&fl, 8);
    flashlog_commit(&fl);
    uint32_t last_seq_before = fl.next_seq - 1;

    /* reinicio limpio */
    flashlog_t fl2;
    CHECK(flashlog_init(&fl2, &hal) == FL_OK, "reinicio limpio: init correcto");
    CHECK(flashlog_pending(&fl2) == 12, "se recuperan 12 pendientes (20 escritos - 8 confirmados)");
    CHECK(fl2.next_seq > last_seq_before, "la secuencia continua (%u > %u): no se reutiliza ninguna",
          (unsigned)fl2.next_seq, (unsigned)last_seq_before);
    CHECK(fl2.boot == fl.boot + 1, "contador de arranques incrementado");

    /* corte de luz a mitad de escritura: solo se escriben 13 de 32 bytes */
    log_record_t r = mk(&fl2, EVT_TEMP, 777);
    h.tear_after = 13;
    int rc = flashlog_append(&fl2, &r);
    CHECK(h.torn == 1 && rc != FL_OK, "se simula un corte de luz a mitad de registro (13/32 bytes escritos)");

    h.dead = 0;      /* vuelve la alimentacion: reinicio */
    flashlog_t fl3;
    CHECK(flashlog_init(&fl3, &hal) == FL_OK, "arranque tras el corte: init correcto");
    CHECK(fl3.st_corrupt >= 1, "el registro a medias se detecta como corrupto (CRC) y se ignora");
    CHECK(flashlog_pending(&fl3) == 12, "los 12 pendientes anteriores siguen intactos");
    log_record_t r2 = mk(&fl3, EVT_TEMP, 888);
    CHECK(flashlog_append(&fl3, &r2) == FL_OK, "se puede seguir escribiendo (se salta el slot dañado)");
    CHECK(flashlog_pending(&fl3) == 13, "13 pendientes tras anadir uno nuevo");

    /* bit-rot: se invierte un bit en un registro antiguo pendiente */
    log_record_t p;
    flashlog_peek_after(&fl3, 8, &p);
    h.mem[(p.seq - 1) * FL_REC_SIZE + 8] &= (uint8_t)~0x80;      /* un bit a 0 */
    flashlog_t fl4;
    flashlog_init(&fl4, &hal);
    CHECK(flashlog_pending(&fl4) == 12, "un registro con un bit alterado se descarta (12 de 13 validos)");
    hal_file_close(&h);
}

/* El anillo da la vuelta: se sobrescribe lo mas antiguo y se cuentan los registros perdidos. */
static void test_flashlog_wrap(void)
{
    SECTION("flashlog: anillo lleno (drop-oldest) y contabilidad de perdidos");
    hal_file_t h; hal_file_open(&h, "", 3 * SECTOR, SECTOR);     /* 3 sectores = 384 slots */
    flash_hal_t hal = hal_file_make(&h);
    flashlog_t fl;
    flashlog_init(&fl, &hal);

    uint32_t total = 600;
    for (uint32_t i = 0; i < total; i++) { log_record_t r = mk(&fl, EVT_TEMP, (int16_t)i); flashlog_append(&fl, &r); }
    printf("         escritos=%u pendientes=%u perdidos=%u sectores borrados=%u\n",
           (unsigned)total, (unsigned)fl.pending, (unsigned)fl.st_dropped, (unsigned)fl.st_erased);
    CHECK(fl.pending + fl.st_dropped == total, "pendientes + perdidos == escritos (nada se pierde sin contarse)");
    CHECK(fl.st_dropped > 0, "al dar la vuelta se pierden los mas antiguos (%u)", (unsigned)fl.st_dropped);

    log_record_t r;
    CHECK(flashlog_peek_after(&fl, 0, &r) == 1 && r.seq == fl.st_dropped + 1,
          "el primer pendiente es el mas antiguo superviviente (seq %u)", (unsigned)r.seq);

    uint32_t prev = 0, count = 0, after = 0;
    while (flashlog_peek_after(&fl, after, &r)) { if (r.seq <= prev) { prev = 0xFFFFFFFF; break; } prev = r.seq; after = r.seq; count++; }
    CHECK(count == fl.pending && prev == total, "lectura en orden estricto creciente hasta seq %u (%u registros)", (unsigned)total, (unsigned)count);
    hal_file_close(&h);
}

/* ------------------------------------------------- enlace simulado + fwd */
typedef struct {
    uint32_t t;                 /* tiempo virtual (ms) */
    int      up;                /* 1 = enlace operativo, 0 = send() falla */
    int      blackhole;         /* 1 = el enlace "traga" tramas sin responder (silencio) */
    int      corrupt_next;      /* corromper la proxima trama LOG recibida (provoca NAK) */
    char     rxq[64][128];      /* lineas pendientes para el ESP32 (ACK/NAK) */
    int      rxn;
    /* receptor */
    uint32_t got[4096]; int ngot;     /* seq recibidas en orden de llegada, sin duplicados */
    uint32_t dup;
    uint32_t last_seq;
    uint32_t temp_events;
} sim_t;

/* Enlace simulado para probar el motor fwd: puede caerse, volver, perder ACK o corromper tramas. */
static int s_send(void *c, const char *buf, size_t len)
{
    sim_t *s = (sim_t *)c;
    if (!s->up) return -1;
    if (s->blackhole) return (int)len;

    char line[160]; memcpy(line, buf, len); line[len] = 0;
    if (s->corrupt_next && !strncmp(line, "LOG,", 4)) { line[6] ^= 0x01; s->corrupt_next = 0; }
    proto_msg_t m; char out[64];
    int pr = proto_parse(line, &m);
    if ((pr == 0 && m.type == P_LOG) || pr == -2)
    {
        if (pr == -2) {   /* CRC malo: el receptor pide reenvio (conoce la seq por el texto) */
            proto_encode_u32(out, sizeof out, "NAK", 0);   /* la seq de una trama danada no es fiable */
        } else {
            uint32_t seq = (uint32_t)m.v[0];
            int dup = 0;
            for (int i = 0; i < s->ngot; i++) if (s->got[i] == seq) dup = 1;
            if (dup) s->dup++; else { s->got[s->ngot++] = seq; if (m.v[3] == EVT_TEMP) s->temp_events++; }
            if (seq > s->last_seq) s->last_seq = seq;
            proto_encode_u32(out, sizeof out, "ACK", seq);
        }
        strcpy(s->rxq[s->rxn++], out);
    }
    else if (m.type == P_PING) { proto_encode_u32(out, sizeof out, "PONG", s->t); strcpy(s->rxq[s->rxn++], out); }
    return (int)len;
}

static int s_recv(void *c, char *buf, size_t max)
{
    sim_t *s = (sim_t *)c;
    if (!s->up) return -1;
    if (s->rxn == 0) return 0;
    strncpy(buf, s->rxq[0], max - 1); buf[max - 1] = 0;
    int n = (int)strlen(buf);
    memmove(s->rxq[0], s->rxq[1], sizeof(s->rxq[0]) * (size_t)(s->rxn - 1));
    s->rxn--;
    return n;
}
static uint32_t s_now(void *c) { return ((sim_t *)c)->t; }
static void s_sleep(void *c, uint32_t ms) { ((sim_t *)c)->t += ms; }

static fwd_mode_t g_modes[64]; static int g_nmodes;
static void s_mode(void *c, fwd_mode_t from, fwd_mode_t to) { (void)c; (void)from; g_modes[g_nmodes++] = to; }

static void tick(fwd_t *f, sim_t *s, uint32_t ms)
{
    s->t += ms;
    fwd_poll(f);
}

/* Comprueba que el receptor simulado ha recibido las secuencias en orden estricto. */
static int in_order(sim_t *s)
{
    for (int i = 1; i < s->ngot; i++) if (s->got[i] <= s->got[i - 1]) return 0;
    return 1;
}

static void connect_link(fwd_t *f, sim_t *s)
{
    s->up = 1; s->blackhole = 0;
    fwd_link_up(f, s->last_seq);
}

/* Motor store&forward: caida y recuperacion del enlace (ONLINE -> OFFLINE -> SYNC -> ONLINE),
 * deteccion de silencio (sin ACK) y reenvio por trama corrupta (NAK). */
static void test_fwd(void)
{
    SECTION("fwd (store & forward): caida y recuperacion del enlace");
    hal_file_t h; hal_file_open(&h, "", 8 * SECTOR, SECTOR);
    flash_hal_t hal = hal_file_make(&h);
    flashlog_t fl; flashlog_init(&fl, &hal);
    sim_t s; memset(&s, 0, sizeof(s)); s.t = 1000;
    fwd_io_t io = { s_send, s_recv, s_now, s_sleep, s_mode, &s };
    fwd_t f; fwd_init(&f, &fl, &io);

    /* --- fase 1: online --- */
    connect_link(&f, &s);
    CHECK(f.mode == FWD_ONLINE, "con el log vacio, al conectar se pasa directo a ONLINE");
    for (int i = 0; i < 20; i++) { fwd_push(&f, EVT_TEMP, 1, (int16_t)(2000 + i), 0); tick(&f, &s, 100); }
    CHECK(s.temp_events == 20 && f.wn == 0, "20 eventos enviados en directo y confirmados (ventana vacia)");
    CHECK(flashlog_pending(&fl) == 0, "en ONLINE no se escribe nada en flash");

    /* --- fase 2: cae el enlace (corte detectado por error de envio) --- */
    s.up = 0;
    fwd_push(&f, EVT_TEMP, 1, 2100, 0);
    CHECK(f.mode == FWD_OFFLINE, "un fallo de envio manda el sistema a OFFLINE");
    CHECK(flashlog_pending(&fl) >= 2, "el evento fallido y el cambio de estado quedan en flash (%u)", (unsigned)flashlog_pending(&fl));
    for (int i = 0; i < 100; i++) { fwd_push(&f, EVT_TEMP, 1, (int16_t)(2200 + i), 0); tick(&f, &s, 100); }
    CHECK(flashlog_pending(&fl) >= 100, "100 eventos mas durante la desconexion: pendientes en flash = %u", (unsigned)flashlog_pending(&fl));

    /* --- fase 3: vuelve el enlace --- */
    connect_link(&f, &s);
    CHECK(f.mode == FWD_SYNC, "al volver el enlace se entra en SYNC (hay atrasos)");
    for (int i = 0; i < 400 && f.mode == FWD_SYNC; i++) { if (i % 3 == 0) fwd_push(&f, EVT_TEMP, 1, (int16_t)(2400 + i), 0); tick(&f, &s, 20); }
    CHECK(f.mode == FWD_ONLINE, "vaciada la flash se vuelve a ONLINE");
    for (int i = 0; i < 20; i++) tick(&f, &s, 50);
    CHECK(flashlog_pending(&fl) == 0, "flash sin pendientes tras la sincronizacion");
    CHECK(in_order(&s), "el receptor ha recibido los registros en orden estricto de seq");
    uint32_t missing = 0;
    for (uint32_t q = 1; q < fl.next_seq; q++) { int ok = 0; for (int i = 0; i < s.ngot; i++) if (s.got[i] == q) ok = 1; if (!ok) missing++; }
    printf("         seq asignadas=%u recibidas=%d duplicados=%u huecos=%u\n", (unsigned)fl.next_seq - 1, s.ngot, (unsigned)s.dup, (unsigned)missing);
    CHECK(missing == 0, "ningun hueco: se han recibido TODAS las secuencias (incluidos cambios de estado)");
    CHECK(f.st.link_downs == 1 && f.st.drained > 100, "1 caida de enlace, %u registros expulsados desde flash", (unsigned)f.st.drained);

    /* --- fase 4: silencio (half-open): el enlace "acepta" pero no contesta --- */
    uint32_t before_downs = f.st.link_downs;
    s.blackhole = 1;
    fwd_push(&f, EVT_TEMP, 1, 3000, 0);
    for (int i = 0; i < 200 && f.mode == FWD_ONLINE; i++) tick(&f, &s, 50);
    CHECK(f.mode == FWD_OFFLINE && f.st.link_downs == before_downs + 1, "sin ACK durante %d ms se declara el enlace caido (deteccion de silencio)", FWD_ACK_TIMEOUT_MS);
    CHECK(flashlog_pending(&fl) >= 1, "el evento sin confirmar se conserva en flash");
    connect_link(&f, &s);
    for (int i = 0; i < 200 && f.mode != FWD_ONLINE; i++) tick(&f, &s, 20);
    uint32_t missing2 = 0;
    for (uint32_t q = 1; q < fl.next_seq; q++) { int ok = 0; for (int i = 0; i < s.ngot; i++) if (s.got[i] == q) ok = 1; if (!ok) missing2++; }
    CHECK(f.mode == FWD_ONLINE && missing2 == 0, "tras recuperarse, el evento atrapado llega al receptor (huecos=0)");

    /* --- fase 5: CRC corrupto en la linea -> NAK -> reenvio --- */
    s.corrupt_next = 1;
    fwd_push(&f, EVT_TEMP, 1, 3100, 0);
    for (int i = 0; i < 10; i++) tick(&f, &s, 20);
    CHECK(f.st.retx == 1 && f.wn == 0, "una trama corrupta provoca NAK y se reenvia (retx=%u)", (unsigned)f.st.retx);
    hal_file_close(&h);
}

/* Reinicio del dispositivo con datos pendientes en la flash: se recuperan y se entregan en orden;
 * si el receptor ya tenia algunos (ACK perdido), los descarta como duplicados. */
static void test_fwd_reboot(void)
{
    SECTION("fwd: reinicio del ESP32 durante la desconexion");
    hal_file_t h; hal_file_open(&h, "", 8 * SECTOR, SECTOR);
    flash_hal_t hal = hal_file_make(&h);
    sim_t s; memset(&s, 0, sizeof(s)); s.t = 1000;
    fwd_io_t io = { s_send, s_recv, s_now, s_sleep, s_mode, &s };

    flashlog_t fl; flashlog_init(&fl, &hal);
    fwd_t f; fwd_init(&f, &fl, &io);
    s.up = 0;
    for (int i = 0; i < 50; i++) { fwd_push(&f, EVT_TEMP, 1, (int16_t)(2000 + i), 0); tick(&f, &s, 100); }
    uint32_t stored = flashlog_pending(&fl);
    CHECK(stored == 50, "50 eventos guardados sin enlace");

    /* "reset": se pierde toda la RAM, solo sobrevive la flash */
    flashlog_t fl2; flashlog_init(&fl2, &hal);
    fwd_t f2; fwd_init(&f2, &fl2, &io);
    CHECK(flashlog_pending(&fl2) == 50, "tras el reinicio se recuperan los 50 pendientes");
    fwd_push(&f2, EVT_BOOT, 0, 0, 1);
    connect_link(&f2, &s);
    for (int i = 0; i < 400 && f2.mode != FWD_ONLINE; i++) tick(&f2, &s, 20);
    for (int i = 0; i < 10; i++) tick(&f2, &s, 20);
    CHECK(f2.mode == FWD_ONLINE && s.temp_events == 50, "los 50 eventos llegan al receptor tras el reinicio y la reconexion");
    CHECK(in_order(&s) && s.dup == 0, "en orden y sin duplicados");

    /* receptor que ya tenia parte de los datos (ACK perdido en el corte) */
    SECTION("fwd: ACK perdido en un corte -> reenvio inocuo (deduplicacion) y READY");
    hal_file_t h2; hal_file_open(&h2, "", 8 * SECTOR, SECTOR);
    flash_hal_t hal2 = hal_file_make(&h2);
    flashlog_t fl3; flashlog_init(&fl3, &hal2);
    sim_t s2; memset(&s2, 0, sizeof(s2)); s2.t = 1000;
    fwd_io_t io2 = { s_send, s_recv, s_now, s_sleep, s_mode, &s2 };
    fwd_t f3; fwd_init(&f3, &fl3, &io2);
    for (int i = 0; i < 30; i++) fwd_push(&f3, EVT_TEMP, 1, (int16_t)i, 0);
    /* el receptor ya habia guardado 1..20 pero sus ACK se perdieron */
    for (uint32_t q = 1; q <= 20; q++) s2.got[s2.ngot++] = q;
    s2.last_seq = 20;
    s2.up = 1;
    fwd_link_up(&f3, s2.last_seq);
    for (int i = 0; i < 300 && f3.mode != FWD_ONLINE; i++) tick(&f3, &s2, 20);
    for (int i = 0; i < 10; i++) tick(&f3, &s2, 20);
    CHECK(s2.dup == 20 && s2.ngot >= 30, "los 20 ya recibidos se reenvian y el receptor los descarta como duplicados (dup=%u)", (unsigned)s2.dup);
    CHECK(flashlog_pending(&fl3) == 0 && f3.mode == FWD_ONLINE, "aun asi todo queda confirmado y se vuelve a ONLINE");

    uint32_t before = fl3.next_seq;
    f3.mode = FWD_OFFLINE;
    fwd_link_up(&f3, 500);   /* el receptor va por delante: p. ej. se borro la NVS al reflashear */
    CHECK(fl3.next_seq >= 501 && fl3.next_seq > before, "si el receptor va por delante, la secuencia salta a %u para no ser descartada", (unsigned)fl3.next_seq);
    hal_file_close(&h); hal_file_close(&h2);
}

#include <math.h>
#include "sensor_model.h"

/* Detector de cambios, temperatura simulada y mediana de tres (votador). */
static void test_sensor_model(void)
{
    SECTION("sensor_model: simulacion del TMR y detector de cambios");
    int16_t temps[] = { 1850, 2500, 3000, 4200 };
    int ok = 1;
    for (int i = 0; i < 4; i++) {
        uint16_t lsb = sim_lsb_from_centi(temps[i]);
        double v = lsb * 3.3 / 4095.0, r = 10000.0 * (3.3 - v) / v;
        double t = 1.0 / (1.0 / 298.15 + log(r / 10000.0) / 3950.0) - 273.15;
        if (fabs(t - temps[i] / 100.0) > 0.1) ok = 0;
    }
    CHECK(ok, "la lectura cruda simulada se convierte de vuelta a la temperatura (error < 0,1 C) con la formula de therm.c");
    CHECK(median3_u16(1, 2, 3) == 2 && median3_u16(3, 1, 2) == 2 && median3_u16(2, 3, 1) == 2 && median3_u16(5, 5, 9) == 5, "valor central de tres lecturas (todas las permutaciones)");
    uint16_t a = sim_lsb_from_centi(2500), b = sim_lsb_from_centi(2500 + 800);
    CHECK((a & 0x0F00) != (b & 0x0F00), "un desvio de 8 C en un sensor cruza la mascara 0x0F00 (el votador lo detecta)");
    chg_detector_t d = { false, 0 };
    CHECK(chg_update(&d, 2500, 50) && !chg_update(&d, 2520, 50) && chg_update(&d, 2551, 50) && chg_update(&d, 2490, 50), "el detector solo notifica cambios >= 0,50 C");
}

int main(void)
{
    printf("=====================================================\n");
    printf(" STF P2 - Pruebas del nucleo (PC) - flashlog / fwd\n");
    printf("=====================================================\n");
    test_crc_protocol();
    test_flashlog_basic();
    test_flashlog_recovery();
    test_flashlog_wrap();
    test_fwd();
    test_fwd_reboot();
    test_sensor_model();
    printf("\n=====================================================\n");
    printf(" RESULTADO: %d correctas, %d fallidas\n", g_pass, g_fail);
    printf("=====================================================\n");
    return g_fail ? 1 : 0;
}
