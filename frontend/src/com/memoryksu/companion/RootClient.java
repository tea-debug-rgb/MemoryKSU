package com.memoryksu.companion;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.TimeUnit;

/** Only the user-approved su client administers scripts; no app-private runtime state. */
final class RootClient {
    private static final String DAEMON = "/data/adb/modules/memoryksu/bin/memk-sud";
    // Match the daemon's 2 MiB response ceiling, including maximally JSON-escaped event batches.
    private static final int MAX_OUTPUT_BYTES = 2 * 1024 * 1024;
    private Process active;
    private volatile boolean cancelled;
    private final byte[] readBuffer = new byte[8192];

    static final class RequestException extends IOException {
        RequestException(String message) { super(message); }
    }

    JSONArray listScripts() throws Exception {
        Object data = call(5000, "list");
        if (!(data instanceof JSONArray)) throw new IOException("Invalid daemon script list");
        return (JSONArray) data;
    }

    JSONArray reviews() throws Exception {
        Object data = call(5000, "reviews");
        if (!(data instanceof JSONArray)) throw new IOException("Invalid daemon review list");
        return (JSONArray) data;
    }

    JSONObject mcpStatus() throws Exception { return object(call(5000, "mcp-status")); }

    void review(String id, String revision, int capabilities, String[] packages, boolean approve) throws Exception {
        if (!approve) {
            call(5000, "review-reject", id, revision);
            return;
        }
        String[] args = new String[4 + packages.length];
        args[0] = "review-approve";
        args[1] = id;
        args[2] = revision;
        args[3] = Integer.toString(capabilities);
        System.arraycopy(packages, 0, args, 4, packages.length);
        call(5000, args);
    }

    JSONObject console(String name, long cursor, String runId) throws Exception {
        return object(call(5000, "console", requireName(name), Long.toString(cursor), runId));
    }

    String openOverlay() throws Exception {
        // Initial user KernelSU approval may take longer than an established lease command.
        String token = object(call(30000, "overlay-open")).getString("token");
        if (token.isEmpty() || token.length() > 256 || token.indexOf('\0') >= 0)
            throw new IOException("Invalid overlay session token");
        return token;
    }

    JSONArray pollOverlay(String token) throws Exception {
        Object events = object(call(3000, "overlay-poll", token)).get("events");
        if (!(events instanceof JSONArray)) throw new IOException("Invalid overlay event response");
        return (JSONArray) events;
    }

    void closeOverlay(String token) throws Exception { call(2000, "overlay-close", token); }

    void setRunning(String name, boolean start) throws Exception {
        String safeName = requireName(name);
        JSONObject state = findScript(listScripts(), safeName);
        if (start) {
            if (!state.getBoolean("enabled")) call(5000, "enable", safeName);
            if (!state.getBoolean("running")) call(5000, "run", safeName);
        } else {
            if (state.getBoolean("running")) call(5000, "stop", safeName);
            if (state.getBoolean("enabled")) call(5000, "disable", safeName);
        }
        // Never retry or roll back an ambiguous mutation. Refresh reports the actual daemon state.
    }

    void cancel() {
        Process process;
        synchronized (this) {
            cancelled = true;
            process = active;
        }
        if (process != null) process.destroyForcibly();
    }

    private static JSONObject object(Object value) throws IOException {
        if (!(value instanceof JSONObject)) throw new IOException("Invalid daemon response object");
        return (JSONObject) value;
    }

    private static JSONObject findScript(JSONArray scripts, String name) throws IOException {
        for (int i = 0; i < scripts.length(); ++i) {
            JSONObject script = scripts.optJSONObject(i);
            if (script != null && name.equals(script.optString("name"))) return script;
        }
        throw new RequestException("Script is no longer installed: " + name);
    }

    static boolean validName(String name) {
        if (name == null || name.isEmpty() || name.length() > 64 ||
                name.charAt(0) == '.' || name.contains("..")) return false;
        for (int i = 0; i < name.length(); ++i) {
            char c = name.charAt(i);
            if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
                    !(c >= '0' && c <= '9') && c != '.' && c != '_' && c != '-') return false;
        }
        return true;
    }

    private static String requireName(String name) throws IOException {
        if (!validName(name)) throw new IOException("Invalid script id");
        return name;
    }

    private Object call(long timeoutMillis, String... args) throws Exception {
        synchronized (this) {
            if (cancelled) throw new InterruptedException("Companion stopped");
        }
        if (Thread.currentThread().isInterrupted()) throw new InterruptedException("Companion stopped");
        StringBuilder shell = new StringBuilder(DAEMON.length() + 64);
        shell.append("exec ").append(quote(DAEMON)).append(' ').append(quote("script"));
        for (String arg : args) shell.append(' ').append(quote(arg));

        // Public Process lifecycle/pipe contract:
        // https://developer.android.com/reference/java/lang/Process
        Process process = new ProcessBuilder("su", "-c", shell.toString()).redirectErrorStream(true).start();
        try {
            synchronized (this) {
                if (cancelled) throw new InterruptedException("Companion stopped");
                active = process;
            }
            close(process.getOutputStream());
            String output = readBounded(process, timeoutMillis).trim();
            JSONObject reply;
            try { reply = new JSONObject(output); }
            catch (Exception failure) {
                // Do not surface raw output: status responses may contain a private pairing token.
                throw new IOException("Invalid or missing response from memk-sud", failure);
            }
            if (!reply.getBoolean("ok"))
                throw new RequestException(reply.optString("error", "memk-sud refused the request"));
            if (process.exitValue() != 0) throw new IOException("KernelSU command exited unsuccessfully");
            return reply.get("data");
        } finally {
            synchronized (this) {
                if (active == process) active = null;
            }
            process.destroyForcibly();
            boolean interrupted = Thread.interrupted();
            try {
                process.waitFor(250, TimeUnit.MILLISECONDS);
            } catch (InterruptedException failure) {
                interrupted = true;
            } finally {
                // There is no blocked reader thread holding a pipe's stream lock.
                close(process.getInputStream());
                close(process.getErrorStream());
                close(process.getOutputStream());
                if (interrupted) Thread.currentThread().interrupt();
            }
        }
    }

    private String readBounded(Process process, long timeoutMillis) throws IOException, InterruptedException {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        InputStream input = process.getInputStream();
        long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(timeoutMillis);
        boolean exited = false;
        // available() bounds each read to bytes that cannot block. One owner drains the pipe;
        // no orphan reader can survive cancellation or hold close() behind a blocking read.
        // https://developer.android.com/reference/java/io/InputStream#available()
        while (true) {
            if (cancelled || Thread.currentThread().isInterrupted())
                throw new InterruptedException("Companion stopped");
            int available = input.available();
            if (available > 0) {
                int count = input.read(readBuffer, 0, Math.min(readBuffer.length, available));
                if (count > 0) {
                    if (count > MAX_OUTPUT_BYTES - output.size())
                        throw new IOException("Daemon response exceeded the UI limit");
                    output.write(readBuffer, 0, count);
                }
            } else if (exited) {
                break;
            }
            long remaining = deadline - System.nanoTime();
            if (remaining <= 0)
                throw new IOException("KernelSU root/daemon command timed out; no automatic retry");
            if (available <= 0)
                exited = process.waitFor(Math.min(25, Math.max(1, TimeUnit.NANOSECONDS.toMillis(remaining))),
                    TimeUnit.MILLISECONDS);
        }
        return StandardCharsets.UTF_8.newDecoder()
            .onMalformedInput(CodingErrorAction.REPORT)
            .onUnmappableCharacter(CodingErrorAction.REPORT)
            .decode(ByteBuffer.wrap(output.toByteArray())).toString();
    }

    private static void close(Closeable stream) {
        try { stream.close(); } catch (IOException ignored) { /* Process is already being destroyed. */ }
    }

    private static String quote(String value) throws IOException {
        if (value == null || value.indexOf('\0') >= 0 || value.length() > 4096)
            throw new IOException("Invalid daemon argument");
        return "'" + value.replace("'", "'\"'\"'") + "'";
    }
}
