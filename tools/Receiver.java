/*
 * Receiver.java - Receptor del log de cambios del ESP32 (STF, Practica 2).
 *
 * Es el "dispositivo" al que el ESP32 envia por Wi-Fi el log de cambios:
 *
 *   - Servidor TCP (puerto 5000) con el protocolo de texto de include/protocol.h:
 *         HELLO / LOG / PING        (ESP32 -> receptor)
 *         READY / ACK / NAK / PONG  (receptor -> ESP32)
 *     Cada trama lleva CRC-32 (java.util.zip.CRC32 == zlib.crc32 == el del ESP32).
 *   - Deduplica por numero de secuencia (el ESP32 entrega "al menos una vez" y
 *     puede reenviar tras un corte), responde siempre ACK y guarda todo en
 *     logs/<dispositivo>.csv (se recupera al reiniciar el receptor).
 *   - Estima la hora real de cada evento aunque llegue tarde:
 *         hora = (hora_de_recepcion_del_HELLO - uptime_del_HELLO) + ts_ms_del_evento
 *     de modo que el log recuperado de la flash aparece con su hora ORIGINAL.
 *   - Dashboard web (http://localhost:8080) con el estado del enlace, grafica con
 *     los periodos sin conexion sombreados, tabla de eventos y botones de
 *     INYECCION DE FALLOS para las demostraciones:
 *         "Cortar enlace": cierra la conexion y rechaza reconexiones N segundos
 *         "Silenciar":     acepta pero deja de contestar N segundos (half-open)
 *
 * Ejecucion (JDK 11+, sin compilar ni instalar nada):
 *     java tools/Receiver.java [--port 5000] [--http 8080] [--dir tools/logs] [--no-color]
 */
import com.sun.net.httpserver.HttpExchange;
import com.sun.net.httpserver.HttpServer;

import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.text.SimpleDateFormat;
import java.util.*;
import java.util.concurrent.Executors;
import java.util.zip.CRC32;

public class Receiver {

    // ------------------------------------------------------------ constantes
    static final String[] MODE = {"OFFLINE", "SYNC", "ONLINE"};
    static final double LATE_S = 3.0;      // retraso > 3 s => "recuperado de la flash"
    static final String CSV_HEADER = "seq,boot,ts_ms,type,src,value,aux,wall,recv_wall,delay_s,recovered";

    static boolean color = true;
    static String R = "\033[0m", DIM = "\033[2m", G = "\033[92m", Y = "\033[93m",
            RED = "\033[91m", CY = "\033[96m", B = "\033[94m", M = "\033[95m";

    /** Escribe una linea de consola con la hora; 'c' es el color ANSI (vacio con --no-color). */
    static synchronized void say(String c, String msg) {
        String ts = new SimpleDateFormat("HH:mm:ss").format(new Date());
        if (color) System.out.println(DIM + "[" + ts + "]" + R + " " + c + msg + R);
        else System.out.println("[" + ts + "] " + msg);
        System.out.flush();
    }

    // ---------------------------------------------------------------- modelo
    /**
     * Un evento recibido. 'wall' es su hora real estimada, 'recvWall' la hora a la que
     * llego, 'delayS' la diferencia y 'recovered' vale 1 si salio de la flash del ESP32.
     */
    static class Rec {
        String dev; long seq, boot, tsMs, type, src, value, aux; double wall, recvWall, delayS; int recovered;
        /** Una linea del fichero CSV persistente (mismas columnas que CSV_HEADER). */
        String csv() {
            return seq + "," + boot + "," + tsMs + "," + type + "," + src + "," + value + "," + aux + ","
                    + String.format(Locale.ROOT, "%.3f,%.3f,%.2f", wall, recvWall, delayS) + "," + recovered;
        }
        /** El mismo evento como objeto JSON para el panel web. */
        String json() {
            return String.format(Locale.ROOT,
                    "{\"dev\":\"%s\",\"seq\":%d,\"boot\":%d,\"ts_ms\":%d,\"type\":%d,\"src\":%d,\"value\":%d,\"aux\":%d,"
                            + "\"wall\":%.3f,\"recv_wall\":%.3f,\"delay_s\":%.2f,\"recovered\":%d}",
                    dev, seq, boot, tsMs, type, src, value, aux, wall, recvWall, delayS, recovered);
        }
    }

    /** Estado de un dispositivo (ESP32): si esta conectado, desde donde y su ultima actividad. */
    static class Dev {
        boolean connected; String addr = ""; long boot; double lastSeen, hello; int sessions;
    }

    /**
     * Estado compartido del receptor: dispositivos, eventos recibidos (indexados por
     * numero de secuencia, lo que permite deduplicar), contadores y los fallos
     * inyectados desde el panel (cutUntil / muteUntil). Persiste en CSV.
     */
    static class State {
        final Path dir;
        final Map<String, Dev> devices = new LinkedHashMap<>();
        final Map<String, TreeMap<Long, Rec>> records = new HashMap<>();
        final Map<String, Double> offsets = new HashMap<>();          // "dev#boot" -> offset (s)
        final List<String[]> linkEvents = new ArrayList<>();          // {t, dev, ev}
        volatile double cutUntil = 0, muteUntil = 0;
        long received, duplicates, badCrc, recovered;

        State(Path dir) throws IOException {
            this.dir = dir;
            Files.createDirectories(dir);
            try (DirectoryStream<Path> ds = Files.newDirectoryStream(dir, "*.csv")) {
                for (Path p : ds) load(p);
            }
        }

        /** Recupera los eventos guardados en un CSV al arrancar, para no perder el historial. */
        void load(Path p) throws IOException {
            String name = p.getFileName().toString();
            String dev = name.substring(0, name.length() - 4);
            int n = 0;
            for (String line : Files.readAllLines(p, StandardCharsets.UTF_8)) {
                if (line.startsWith("seq") || line.isBlank()) continue;
                String[] f = line.split(",");
                if (f.length < 11) continue;
                try {
                    Rec r = new Rec();
                    r.dev = dev; r.seq = Long.parseLong(f[0]); r.boot = Long.parseLong(f[1]); r.tsMs = Long.parseLong(f[2]);
                    r.type = Long.parseLong(f[3]); r.src = Long.parseLong(f[4]); r.value = Long.parseLong(f[5]);
                    r.aux = Long.parseLong(f[6]); r.wall = Double.parseDouble(f[7]); r.recvWall = Double.parseDouble(f[8]);
                    r.delayS = Double.parseDouble(f[9]); r.recovered = Integer.parseInt(f[10]);
                    records.computeIfAbsent(dev, k -> new TreeMap<>()).put(r.seq, r);
                    received++; recovered += r.recovered; n++;
                } catch (NumberFormatException ignored) { }
            }
            say(DIM, "Cargado " + name + ": " + n + " registros previos");
        }

        synchronized Dev device(String id) { return devices.computeIfAbsent(id, k -> new Dev()); }
        /** Ultima secuencia almacenada del dispositivo: es lo que se le declara en READY. */
        synchronized long lastSeq(String dev) {
            TreeMap<Long, Rec> m = records.get(dev);
            return (m == null || m.isEmpty()) ? 0 : m.lastKey();
        }

        /**
         * Almacena un evento LOG. Si su secuencia ya existe es un duplicado (reenvio tras
         * un corte) y se descarta devolviendo null. En otro caso calcula su hora real
         * con el desfase del arranque y lo marca como recuperado si llego con retraso.
         */
        synchronized Rec add(String dev, long[] v, double now) throws IOException {
            long seq = v[0], boot = v[1], ts = v[2];
            TreeMap<Long, Rec> m = records.computeIfAbsent(dev, k -> new TreeMap<>());
            if (m.containsKey(seq)) { duplicates++; return null; }
            Double off = offsets.get(dev + "#" + boot);
            Rec r = new Rec();
            r.dev = dev; r.seq = seq; r.boot = boot; r.tsMs = ts; r.type = v[3]; r.src = v[4]; r.value = v[5]; r.aux = v[6];
            r.wall = off != null ? off + ts / 1000.0 : now;
            r.delayS = Math.max(0, now - r.wall);
            r.recvWall = now;
            // Si no se conoce el reloj de ese arranque (el ESP32 se reinicio), el dato viene de la flash
            r.recovered = (off == null || r.delayS > LATE_S) ? 1 : 0;
            m.put(seq, r);
            received++; recovered += r.recovered;
            Path p = dir.resolve(dev + ".csv");
            boolean isNew = !Files.exists(p);
            try (BufferedWriter w = Files.newBufferedWriter(p, StandardCharsets.UTF_8,
                    StandardOpenOption.CREATE, StandardOpenOption.APPEND)) {
                if (isNew) w.write(CSV_HEADER + "\n");
                w.write(r.csv() + "\n");
            }
            return r;
        }

        /** Anota una conexion o desconexion para dibujar los periodos sin enlace en la grafica. */
        synchronized void linkEvent(String dev, String ev) {
            linkEvents.add(new String[]{String.format(Locale.ROOT, "%.3f", now()), dev, ev});
        }

        /**
         * Foto del estado en JSON para el panel (/api/state): dispositivos, ultimos 600
         * eventos, huecos de numeracion (con su causa: "reinicio" o "perdida"),
         * contadores y eventos de enlace.
         */
        synchronized String snapshot() {
            double now = now();
            List<Rec> all = new ArrayList<>();
            for (TreeMap<Long, Rec> m : records.values()) all.addAll(m.values());
            all.sort(Comparator.comparingLong(r -> r.seq));
            StringBuilder gaps = new StringBuilder("[");
            long lost = 0; int ng = 0; Rec prev = null;
            List<String> gl = new ArrayList<>();
            for (Rec r : all) {
                if (prev != null && r.seq != prev.seq + 1) {
                    long n = r.seq - prev.seq - 1;
                    String reason = r.boot != prev.boot ? "reinicio" : "perdida";
                    if (reason.equals("perdida")) lost += n;
                    gl.add(String.format("{\"from\":%d,\"to\":%d,\"n\":%d,\"reason\":\"%s\"}", prev.seq + 1, r.seq - 1, n, reason));
                }
                prev = r;
            }
            for (int i = Math.max(0, gl.size() - 20); i < gl.size(); i++) { if (ng++ > 0) gaps.append(","); gaps.append(gl.get(i)); }
            gaps.append("]");

            StringBuilder sb = new StringBuilder("{");
            sb.append(String.format(Locale.ROOT, "\"now\":%.3f,", now));
            sb.append("\"devices\":{");
            int i = 0;
            for (Map.Entry<String, Dev> e : devices.entrySet()) {
                Dev d = e.getValue();
                if (i++ > 0) sb.append(",");
                sb.append(String.format(Locale.ROOT, "\"%s\":{\"connected\":%b,\"addr\":\"%s\",\"boot\":%d,\"last_seen\":%.3f,\"hello\":%.3f,\"sessions\":%d}",
                        e.getKey(), d.connected, d.addr, d.boot, d.lastSeen, d.hello, d.sessions));
            }
            sb.append("},\"records\":[");
            int from = Math.max(0, all.size() - 600);
            for (int k = from; k < all.size(); k++) { if (k > from) sb.append(","); sb.append(all.get(k).json()); }
            sb.append("],");
            sb.append("\"total\":").append(all.size()).append(",");
            sb.append("\"gaps\":").append(gaps).append(",\"gaps_lost\":").append(lost).append(",");
            sb.append(String.format("\"stats\":{\"received\":%d,\"duplicates\":%d,\"bad_crc\":%d,\"recovered\":%d},", received, duplicates, badCrc, recovered));
            sb.append("\"link_events\":[");
            int s = Math.max(0, linkEvents.size() - 60);
            for (int k = s; k < linkEvents.size(); k++) {
                String[] e = linkEvents.get(k);
                if (k > s) sb.append(",");
                sb.append("{\"t\":").append(e[0]).append(",\"dev\":\"").append(e[1]).append("\",\"ev\":\"").append(e[2]).append("\"}");
            }
            sb.append("],");
            sb.append(String.format(Locale.ROOT, "\"cut_left\":%.2f,\"mute_left\":%.2f}", Math.max(0, cutUntil - now), Math.max(0, muteUntil - now)));
            return sb.toString();
        }
    }

    /** Hora actual en segundos (con decimales). */
    static double now() { return System.currentTimeMillis() / 1000.0; }

    // -------------------------------------------------------------- protocolo
    /** CRC-32 del texto: el mismo algoritmo que usa el firmware (src/crc32.c). */
    static long crc(String s) {
        CRC32 c = new CRC32();
        c.update(s.getBytes(StandardCharsets.US_ASCII));
        return c.getValue();
    }

    /** Construye una trama de respuesta: "payload*CRC32\n". */
    static byte[] frame(String payload) {
        return String.format("%s*%08X\n", payload, crc(payload)).getBytes(StandardCharsets.US_ASCII);
    }

    /** Devuelve los campos (tipo + datos) o null si el CRC/formato es incorrecto. */
    static String[] parse(String line) {
        line = line.trim();
        int star = line.lastIndexOf('*');
        if (star < 0 || line.length() - star - 1 != 8) return null;
        String payload = line.substring(0, star);
        try {
            if (Long.parseLong(line.substring(star + 1), 16) != crc(payload)) return null;
        } catch (NumberFormatException e) { return null; }
        return payload.split(",", -1);
    }

    // ------------------------------------------------------------------ TCP
    /**
     * Atiende una conexion del ESP32 (un hilo por conexion). Acumula los bytes hasta
     * completar lineas y las procesa con onLine(). Aplica los fallos inyectados: en un
     * "corte" cierra la conexion y en "silencio" lee pero no contesta (half-open).
     */
    static void serve(Socket sock, State st) {
        String addr = sock.getRemoteSocketAddress().toString().replace("/", "");
        String dev = null;
        try {
            sock.setSoTimeout(500);
            sock.setTcpNoDelay(true);
            InputStream in = sock.getInputStream();
            OutputStream out = sock.getOutputStream();
            ByteArrayOutputStream buf = new ByteArrayOutputStream();
            byte[] chunk = new byte[2048];
            while (true) {
                if (now() < st.cutUntil) {
                    say(RED, "[FALLO INYECTADO] corte de enlace: se cierra la conexion de " + (dev != null ? dev : addr));
                    return;
                }
                int n;
                try { n = in.read(chunk); } catch (SocketTimeoutException e) { continue; }
                if (n < 0) return;
                if (now() < st.muteUntil) continue;          // "silenciado": se lee pero no se contesta
                buf.write(chunk, 0, n);
                byte[] all = buf.toByteArray();
                int start = 0;
                for (int i = 0; i < all.length; i++) {
                    if (all[i] == '\n') {
                        dev = onLine(st, out, addr, dev, new String(all, start, i - start, StandardCharsets.US_ASCII));
                        start = i + 1;
                    }
                }
                buf.reset();
                buf.write(all, start, all.length - start);
            }
        } catch (IOException ignored) {
        } finally {
            if (dev != null) {
                st.device(dev).connected = false;
                st.linkEvent(dev, "disconnected");
                say(RED, "- " + dev + " DESCONECTADO (" + addr + ")");
            }
            try { sock.close(); } catch (IOException ignored) { }
        }
    }

    /**
     * Procesa una trama completa y devuelve el identificador del dispositivo.
     *   HELLO -> registra la sesion, calcula el desfase de reloj y contesta READY.
     *   LOG   -> almacena (o descarta si es duplicado) y contesta ACK en ambos casos.
     *   PING  -> contesta PONG.
     * Una trama LOG con CRC erroneo se contesta con NAK para que el ESP32 reenvie.
     */
    static String onLine(State st, OutputStream out, String addr, String dev, String line) throws IOException {
        double now = now();
        String[] f = parse(line);
        if (f == null) {
            if (line.startsWith("LOG,")) {
                st.badCrc++;
                say(Y, "  trama LOG con CRC erroneo: se envia NAK (el ESP32 reenviara la ventana)");
                out.write(frame("NAK,0"));
            }
            return dev;
        }
        if (dev != null) st.device(dev).lastSeen = now;

        switch (f[0]) {
            case "HELLO": {
                dev = f[1];
                long boot = Long.parseLong(f[2]), up = Long.parseLong(f[3]), pend = Long.parseLong(f[5]);
                Dev d = st.device(dev);
                synchronized (st) {
                    d.connected = true; d.addr = addr; d.boot = boot; d.lastSeen = now; d.hello = now; d.sessions++;
                    st.offsets.put(dev + "#" + boot, now - up / 1000.0);
                }
                long last = st.lastSeq(dev);
                st.linkEvent(dev, "connected");
                say(G, String.format(Locale.ROOT, "+ %s CONECTADO desde %s  (arranque #%d, uptime %.1fs, pendientes en su flash: %d)  ->  READY last_seq=%d",
                        dev, addr, boot, up / 1000.0, pend, last));
                out.write(frame("READY," + last));
                break;
            }
            case "LOG": {
                if (dev == null) break;
                long[] v = new long[7];
                for (int i = 0; i < 7; i++) v[i] = Long.parseLong(f[i + 1]);
                Rec r = st.add(dev, v, now);
                out.write(frame("ACK," + v[0]));
                if (r == null) { say(DIM, "  #" + v[0] + " duplicado: se descarta (ya almacenado), ACK de nuevo"); break; }
                String how = r.recovered == 0 ? "directo"
                        : r.delayS > 0 ? M + String.format(Locale.ROOT, "RECUPERADO de la flash (retraso %.1f s)", r.delayS) + R
                        : M + "RECUPERADO de la flash (de un arranque anterior)" + R;
                if (r.type == 2) say(CY, String.format(Locale.ROOT, "LOG #%-5d TEMP  %6.2f C        %s", r.seq, r.value / 100.0, how));
                else if (r.type == 3) say(B, String.format("LOG #%-5d ESTADO %s -> %s   %s", r.seq, modeName(r.aux), modeName(r.value), how));
                else if (r.type == 1) say(B, String.format("LOG #%-5d BOOT   arranque #%d (motivo reset %d)   %s", r.seq, r.boot, r.aux, how));
                else if (r.type == 5) say(Y, String.format("LOG #%-5d FALLO  sensor discrepante=%d salud=%d (0 ok, 1 aviso, 2 critico)   %s", r.seq, r.value, r.aux, how));
                else say(RED, String.format("LOG #%-5d OVERFLOW %d registros perdidos por flash llena   %s", r.seq, r.aux, how));
                break;
            }
            case "PING":
                if (dev != null) out.write(frame("PONG," + (f.length > 1 ? f[1] : "0")));
                break;
            default:
        }
        return dev;
    }

    /** Nombre del estado del enlace a partir de su codigo (0 OFFLINE, 1 SYNC, 2 ONLINE). */
    static String modeName(long m) { return (m >= 0 && m < MODE.length) ? MODE[(int) m] : String.valueOf(m); }

    // ----------------------------------------------------------------- HTTP
    static void send(HttpExchange ex, int code, byte[] body, String type) throws IOException {
        ex.getResponseHeaders().set("Content-Type", type);
        ex.getResponseHeaders().set("Cache-Control", "no-store");
        ex.sendResponseHeaders(code, body.length);
        try (OutputStream o = ex.getResponseBody()) { o.write(body); }
    }

    static double param(HttpExchange ex, double def) {
        String q = ex.getRequestURI().getQuery();
        if (q != null) for (String p : q.split("&")) if (p.startsWith("s=")) try { return Double.parseDouble(p.substring(2)); } catch (NumberFormatException ignored) { }
        return def;
    }

    /**
     * Servidor web del panel. Rutas: "/" (pagina), /api/state (estado en JSON),
     * /api/cut?s=N (corta el enlace N s), /api/mute?s=N (silencia N s) y /api/heal
     * (retira los fallos inyectados).
     */
    static void startHttp(int port, State st, Path webDir) throws IOException {
        HttpServer http = HttpServer.create(new InetSocketAddress(port), 0);
        http.setExecutor(Executors.newFixedThreadPool(4));
        http.createContext("/", ex -> {
            if (ex.getRequestURI().getPath().equals("/") || ex.getRequestURI().getPath().equals("/index.html"))
                send(ex, 200, Files.readAllBytes(webDir.resolve("index.html")), "text/html; charset=utf-8");
            else send(ex, 404, "not found".getBytes(), "text/plain");
        });
        http.createContext("/api/state", ex -> send(ex, 200, st.snapshot().getBytes(StandardCharsets.UTF_8), "application/json"));
        http.createContext("/api/cut", ex -> {
            double s = param(ex, 20); st.cutUntil = now() + s;
            say(RED, String.format(Locale.ROOT, "[FALLO INYECTADO] corte de enlace durante %.0f s", s));
            send(ex, 200, "{}".getBytes(), "application/json");
        });
        http.createContext("/api/mute", ex -> {
            double s = param(ex, 15); st.muteUntil = now() + s;
            say(RED, String.format(Locale.ROOT, "[FALLO INYECTADO] receptor mudo (no contesta) durante %.0f s", s));
            send(ex, 200, "{}".getBytes(), "application/json");
        });
        http.createContext("/api/heal", ex -> {
            st.cutUntil = st.muteUntil = 0;
            say(G, "[FALLO INYECTADO] fallos retirados");
            send(ex, 200, "{}".getBytes(), "application/json");
        });
        http.start();
    }

    // ----------------------------------------------------------------- main
    /** Lee las opciones, arranca el panel web y acepta conexiones TCP del ESP32 para siempre. */
    public static void main(String[] args) throws Exception {
        int port = 5000, httpPort = 8080;
        Path here = Paths.get(System.getProperty("user.dir"));
        Path toolsDir = Files.exists(Paths.get("tools/web/index.html")) ? Paths.get("tools")
                : Files.exists(Paths.get("web/index.html")) ? Paths.get(".") : here;
        Path dir = toolsDir.resolve("logs");
        for (int i = 0; i < args.length; i++) {
            switch (args[i]) {
                case "--port": port = Integer.parseInt(args[++i]); break;
                case "--http": httpPort = Integer.parseInt(args[++i]); break;
                case "--dir": dir = Paths.get(args[++i]); break;
                case "--no-color": color = false; R = DIM = G = Y = RED = CY = B = M = ""; break;
                default:
            }
        }
        State st = new State(dir);
        ServerSocket ss = new ServerSocket();
        ss.setReuseAddress(true);
        ss.bind(new InetSocketAddress(port));
        startHttp(httpPort, st, toolsDir.resolve("web"));

        String ip = "?";
        try (DatagramSocket ds = new DatagramSocket()) { ds.connect(InetAddress.getByName("8.8.8.8"), 80); ip = ds.getLocalAddress().getHostAddress(); }
        catch (Exception ignored) { }
        say(G, "Receptor listo. TCP :" + port + "  |  Dashboard http://localhost:" + httpPort + "  |  IP de este equipo: " + ip);
        say(DIM, "Pon SERVER_IP \"" + ip + "\" en include/secrets.h del ESP32. Ctrl+C para salir.");

        while (true) {
            Socket s = ss.accept();
            Thread t = new Thread(() -> serve(s, st), "conn-" + s.getPort());
            t.setDaemon(true);
            t.start();
        }
    }
}
