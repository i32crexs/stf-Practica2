/******************************************************************************
* FILENAME : fwd.c
*
* DESCRIPTION : Motor store & forward. Ver fwd.h.
*
* Sistemas Tolerantes a Fallos - Universidad de Cordoba
******************************************************************************/
#include <string.h>
#include "fwd.h"
#include "protocol.h"

const char *fwd_mode_name(fwd_mode_t m)
{
    switch (m)
    {
        case FWD_OFFLINE: return "OFFLINE";
        case FWD_SYNC:    return "SYNC";
        case FWD_ONLINE:  return "ONLINE";
    }
    return "?";
}

static uint32_t now(fwd_t *f) { return f->io.now_ms(f->io.ctx); }

/* ---------------------------------------------------------------- ventana */
static void win_push(fwd_t *f, const log_record_t *r)
{
    f->win[f->wn].rec = *r;
    f->win[f->wn].sent_ms = now(f);
    f->wn++;
    if (r->seq > f->max_sent) f->max_sent = r->seq;
}

/* elimina la entrada con esa seq (ACK por registro); devuelve 1 si existia */
static uint32_t win_ack(fwd_t *f, uint32_t seq)
{
    uint8_t keep = 0;
    uint32_t removed = 0;
    for (uint8_t i = 0; i < f->wn; i++)
    {
        if (f->win[i].rec.seq == seq) { removed++; continue; }
        if (keep != i) f->win[keep] = f->win[i];
        keep++;
    }
    f->wn = keep;
    return removed;
}

/* --------------------------------------------------------------- flash/tx */
static int store_flash(fwd_t *f, const log_record_t *r)
{
    int rc = flashlog_append(f->log, r);
    if (rc != FL_OK)
    {
        f->st.flash_errors++;
        f->st.flash_fail_consec++;
        return rc;
    }
    f->st.flash_fail_consec = 0;
    f->st.stored++;

    /* Si al escribir se sobrescribieron registros pendientes, se deja constancia
     * en el propio log (un unico aviso, sin recursion). */
    uint32_t lost = flashlog_take_dropped(f->log);
    if (lost && !f->in_overflow)
    {
        f->in_overflow = true;
        log_record_t o;
        memset(&o, 0, sizeof(o));
        o.seq = flashlog_alloc_seq(f->log);
        o.boot = f->log->boot;
        o.ts_ms = now(f);
        o.type = EVT_OVERFLOW;
        o.aux = (int32_t)lost;
        (void)store_flash(f, &o);
        f->in_overflow = false;
    }
    return FL_OK;
}

static int send_record(fwd_t *f, const log_record_t *r)
{
    char line[96];
    int n = proto_encode_log(line, sizeof(line), r);
    if (n < 0) return -1;
    if (f->io.send(f->io.ctx, line, (size_t)n) < 0) return -1;
    f->st.sent++;
    f->last_tx_ms = now(f);
    return 0;
}

static void send_simple(fwd_t *f, const char *tag)
{
    char line[48];
    int n = proto_encode_u32(line, sizeof(line), tag, now(f));
    if (n > 0 && f->io.send(f->io.ctx, line, (size_t)n) >= 0)
        f->last_tx_ms = now(f);
    else
        fwd_link_down(f);
}

/* ------------------------------------------------------------------ modos */
static log_record_t make_rec(fwd_t *f, uint32_t ts, uint8_t type, uint8_t src,
                             int16_t value, int32_t aux)
{
    log_record_t r;
    memset(&r, 0, sizeof(r));
    r.seq   = flashlog_alloc_seq(f->log);
    r.boot  = f->log->boot;
    r.ts_ms = ts;
    r.type  = type;
    r.src   = src;
    r.value = value;
    r.aux   = aux;
    return r;
}

static void set_mode(fwd_t *f, fwd_mode_t to)
{
    fwd_mode_t from = f->mode;
    if (from == to) return;
    f->mode = to;
    if (f->io.on_mode) f->io.on_mode(f->io.ctx, from, to);
    /* el propio cambio de estado queda registrado en el log */
    fwd_push(f, EVT_STATE, 0, (int16_t)to, (int32_t)from);
}

void fwd_init(fwd_t *f, flashlog_t *log, const fwd_io_t *io)
{
    memset(f, 0, sizeof(*f));
    f->log  = log;
    f->io   = *io;
    f->mode = FWD_OFFLINE;
}

/* ------------------------------------------------------------------- push */
int fwd_push_ts(fwd_t *f, uint32_t ts_ms, uint8_t type, uint8_t src, int16_t value, int32_t aux)
{
    log_record_t r = make_rec(f, ts_ms, type, src, value, aux);

    if (f->mode == FWD_ONLINE)
    {
        /* Ventana llena: se espera (acotado) a que lleguen ACK. Nunca se
         * adelanta un registro a otros que aun no estan persistidos. */
        while (f->wn >= FWD_WINDOW && f->mode == FWD_ONLINE)
        {
            fwd_poll(f);
            if (f->wn >= FWD_WINDOW && f->mode == FWD_ONLINE)
                f->io.sleep_ms(f->io.ctx, 5);
        }
    }

    if (f->mode == FWD_ONLINE)
    {
        win_push(f, &r);                 /* primero a la ventana: si el envio falla,   */
        if (send_record(f, &r) < 0)      /* fwd_link_down() lo vuelca a flash con el resto */
            fwd_link_down(f);
        return FL_OK;
    }
    return store_flash(f, &r);           /* OFFLINE o SYNC */
}

int fwd_push(fwd_t *f, uint8_t type, uint8_t src, int16_t value, int32_t aux)
{
    return fwd_push_ts(f, now(f), type, src, value, aux);
}

/* ------------------------------------------------------------- transiciones */
void fwd_link_up(fwd_t *f, uint32_t receiver_last_seq)
{
    f->wn = 0;
    f->last_rx_ms = f->last_tx_ms = now(f);

    /* No se recorta nada por lo que diga el receptor (si un ACK se perdio, el
     * reenvio es inocuo: el receptor deduplica por seq). Pero si el receptor va
     * POR DELANTE (p. ej. se borro la NVS al reflashear), las nuevas secuencias
     * deben continuar a partir de la suya para no ser descartadas como duplicadas. */
    if (receiver_last_seq)
        flashlog_bump_seq(f->log, receiver_last_seq + 1u);

    f->sync_sent_seq = f->log->acked;
    f->max_sent = f->log->acked;
    f->last_commit_ack = f->log->acked;

    set_mode(f, flashlog_pending(f->log) > 0 ? FWD_SYNC : FWD_ONLINE);
}

void fwd_link_down(fwd_t *f)
{
    if (f->mode == FWD_OFFLINE) return;
    fwd_mode_t was = f->mode;

    /* Lo enviado y no confirmado en ONLINE aun no esta en flash: se vuelca en
     * orden. En SYNC la ventana ya esta en flash y se reenviara tras reconectar. */
    uint8_t n = f->wn;
    fwd_slot_t copy[FWD_WINDOW];
    memcpy(copy, f->win, sizeof(copy));
    f->wn = 0;
    f->mode = FWD_OFFLINE;
    f->st.link_downs++;

    if (was == FWD_ONLINE)
        for (uint8_t i = 0; i < n; i++)
            (void)store_flash(f, &copy[i].rec);

    (void)flashlog_commit(f->log);
    if (f->io.on_mode) f->io.on_mode(f->io.ctx, was, FWD_OFFLINE);
    fwd_push(f, EVT_STATE, 0, (int16_t)FWD_OFFLINE, (int32_t)was);
}

/* ------------------------------------------------------------------- poll */
static void on_ack(fwd_t *f, uint32_t seq)
{
    uint32_t n = win_ack(f, seq);
    f->st.acked += n;

    /* ACK acumulado seguro: todo lo anterior al mas antiguo en vuelo esta confirmado;
     * con la ventana vacia, todo lo enviado esta confirmado. */
    uint32_t cum = f->wn ? f->win[0].rec.seq - 1u : f->max_sent;
    if (cum > f->log->acked)
        flashlog_ack(f->log, cum);

    if (f->log->acked - f->last_commit_ack >= FWD_COMMIT_EVERY)
    {
        (void)flashlog_commit(f->log);
        f->last_commit_ack = f->log->acked;
    }
}

/* NAK: el receptor recibio una trama danada (su numero de secuencia tampoco es
 * fiable), asi que se reenvia TODA la ventana; los duplicados son inocuos. */
static void on_nak(fwd_t *f)
{
    for (uint8_t i = 0; i < f->wn; i++)
    {
        f->st.retx++;
        f->win[i].sent_ms = now(f);
        if (send_record(f, &f->win[i].rec) < 0) { fwd_link_down(f); return; }
    }
}

static void rx(fwd_t *f)
{
    char line[160];
    for (int i = 0; i < 32 && f->mode != FWD_OFFLINE; i++)
    {
        int n = f->io.recv_line(f->io.ctx, line, sizeof(line));
        if (n == 0) return;
        if (n < 0) { fwd_link_down(f); return; }

        f->last_rx_ms = now(f);
        proto_msg_t m;
        if (proto_parse(line, &m) != 0) { f->st.bad_frames++; continue; }

        switch (m.type)
        {
            case P_ACK: if (m.n >= 1) on_ack(f, (uint32_t)m.v[0]); break;
            case P_NAK: on_nak(f); break;
            default: break;      /* PONG y otros: solo sirven de latido */
        }
    }
}

void fwd_poll(fwd_t *f)
{
    if (f->mode == FWD_OFFLINE) return;

    rx(f);
    if (f->mode == FWD_OFFLINE) return;

    uint32_t t = now(f);

    if (f->wn && t - f->win[0].sent_ms > FWD_ACK_TIMEOUT_MS) { fwd_link_down(f); return; }
    if (t - f->last_rx_ms > FWD_DEAD_MS)                    { fwd_link_down(f); return; }

    if (f->mode == FWD_SYNC)
    {
        while (f->wn < FWD_WINDOW)
        {
            log_record_t r;
            if (!flashlog_peek_after(f->log, f->sync_sent_seq, &r)) break;
            win_push(f, &r);
            f->sync_sent_seq = r.seq;
            f->st.drained++;
            if (send_record(f, &r) < 0) { fwd_link_down(f); return; }
        }
        if (f->wn == 0 && !flashlog_peek_after(f->log, f->sync_sent_seq, &(log_record_t){0}))
        {
            (void)flashlog_commit(f->log);
            f->last_commit_ack = f->log->acked;
            set_mode(f, FWD_ONLINE);
        }
    }

    if (f->mode != FWD_OFFLINE && now(f) - f->last_tx_ms > FWD_PING_MS)
        send_simple(f, "PING");
}
