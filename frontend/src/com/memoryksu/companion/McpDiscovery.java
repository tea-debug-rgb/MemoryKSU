package com.memoryksu.companion;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.ext.SdkExtensions;

import org.json.JSONObject;
import java.util.HashMap;
import java.util.Map;

/** Main-thread-only advertisement of verified daemon state. Never retains the pairing token.
 * https://developer.android.com/develop/connectivity/wifi/use-nsd
 * https://developer.android.com/reference/android/net/nsd/NsdServiceInfo#setNetwork(android.net.Network)
 * https://developer.android.com/reference/android/net/ConnectivityManager#registerNetworkCallback(android.net.NetworkRequest,android.net.ConnectivityManager.NetworkCallback,android.os.Handler)
 */
final class McpDiscovery {
    private final Handler main;
    private final NsdManager nsd;
    private final ConnectivityManager connectivity;
    private final Map<Network, LinkProperties> networks = new HashMap<>();
    private String address = "";
    private int port;
    private boolean closed;
    private boolean watching;
    private Registration registration;
    private String state = "MCP discovery off";
    private final boolean scoped;

    McpDiscovery(Context context, Handler handler) {
        main = handler;
        nsd = context.getSystemService(NsdManager.class);
        connectivity = context.getSystemService(ConnectivityManager.class);
        // Network-scoped advertisements arrived in T extension 3. Older supported
        // devices use the public legacy registration, still gated on matching Wi-Fi
        // and actual daemon state. Only the daemon binds/accepts MCP connections.
        scoped = Build.VERSION.SDK_INT >= 33 && SdkExtensions.getExtensionVersion(33) >= 3;
        try {
            connectivity.registerNetworkCallback(new NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN).build(), callback, main);
            watching = true;
        } catch (RuntimeException failure) { watching = false; }
    }

    private final ConnectivityManager.NetworkCallback callback = new ConnectivityManager.NetworkCallback() {
        @Override public void onLinkPropertiesChanged(Network network, LinkProperties properties) {
            if (closed) return;
            networks.put(network, properties); reconcile();
        }
        @Override public void onLost(Network network) {
            networks.remove(network); reconcile();
        }
    };

    String description() { return state; }

    void update(JSONObject status) {
        if (closed) return;
        address = status.optBoolean("enabled") ? status.optString("address", "") : "";
        port = status.optBoolean("enabled") ? status.optInt("port", 0) : 0;
        reconcile();
    }

    private Network matchingNetwork() {
        if (address.isEmpty() || port < 1 || port > 65535) return null;
        for (Map.Entry<Network, LinkProperties> entry : networks.entrySet()) {
            for (LinkAddress link : entry.getValue().getLinkAddresses()) {
                if (address.equals(link.getAddress().getHostAddress())) return entry.getKey();
            }
        }
        return null;
    }

    private void reconcile() {
        Network network = closed || !watching ? null : matchingNetwork();
        if (registration != null) {
            if (network == null || !network.equals(registration.network) ||
                    !address.equals(registration.address) || port != registration.port) {
                if (!registration.retired) state = "Withdrawing MCP discovery";
                registration.retire();
            }
            return;
        }
        if (network == null) {
            state = closed || address.isEmpty() ? "MCP discovery off"
                : !watching ? "MCP discovery unavailable · manual pairing"
                : "MCP discovery waiting for matching Wi-Fi";
            return;
        }
        Registration next = new Registration(network, address, port);
        registration = next;
        NsdServiceInfo service = new NsdServiceInfo();
        service.setServiceName("MemoryKSU");
        service.setServiceType("_memoryksu._tcp");
        service.setPort(port);
        if (scoped) service.setNetwork(network);
        // No TXT attributes, tokens, script identifiers, or logs.
        state = "Registering MCP discovery";
        try { nsd.registerService(service, NsdManager.PROTOCOL_DNS_SD, next); }
        catch (RuntimeException failure) {
            registration = null;
            state = "MCP discovery refused by Android · manual pairing";
        }
    }

    void close() {
        closed = true; address = ""; port = 0;
        if (watching) {
            connectivity.unregisterNetworkCallback(callback);
            watching = false;
        }
        networks.clear(); reconcile();
    }

    private final class Registration implements NsdManager.RegistrationListener {
        final Network network;
        final String address;
        final int port;
        boolean registered, retired, unregistering;
        Registration(Network network, String address, int port) {
            this.network = network; this.address = address; this.port = port;
        }
        void retire() {
            retired = true;
            if (!registered || unregistering) return;
            unregistering = true;
            try { nsd.unregisterService(this); }
            catch (IllegalArgumentException failure) {
                if (registration == this) registration = null;
            }
        }
        @Override public void onServiceRegistered(NsdServiceInfo info) {
            main.post(() -> {
                registered = true;
                if (retired || closed) retire();
                else {
                    state = scoped ? "MCP advertised on Wi-Fi" : "MCP advertised · legacy Android NSD";
                    reconcile();
                }
            });
        }
        @Override public void onRegistrationFailed(NsdServiceInfo info, int error) {
            main.post(() -> {
                if (registration == this) registration = null;
                state = "MCP discovery failed (" + error + ") · manual pairing";
            });
        }
        @Override public void onServiceUnregistered(NsdServiceInfo info) {
            main.post(() -> { if (registration == this) registration = null; reconcile(); });
        }
        @Override public void onUnregistrationFailed(NsdServiceInfo info, int error) {
            // Do not register a duplicate when Android has not confirmed withdrawal.
            // The process/system owns final cleanup; no hidden API or native fallback.
            main.post(() -> {
                retired = true;
                state = "Android failed to withdraw MCP discovery (" + error + ")";
            });
        }
    }
}
