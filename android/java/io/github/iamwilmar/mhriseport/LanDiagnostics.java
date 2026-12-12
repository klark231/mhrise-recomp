package io.github.iamwilmar.mhriseport;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.Handler;
import android.os.HandlerThread;

import java.io.File;
import java.util.HashMap;
import java.util.Map;

final class LanDiagnostics {
    static { System.loadLibrary("nnsdk"); }

    private static native void nativeRecord(String directory, String event);

    private final String directory;
    private final ConnectivityManager connectivity;
    private final WifiManager wifi;
    private final HandlerThread thread = new HandlerThread("LAN diagnostics");
    private final Handler handler;
    private final Map<String, Integer> accessPoints = new HashMap<>();
    private String lastWifi;
    private int lastRssi = -127;
    private boolean watchingWifi, watchingDefault;

    LanDiagnostics(Context context, File folder) {
        directory = folder.getAbsolutePath();
        connectivity = context.getSystemService(ConnectivityManager.class);
        wifi = context.getApplicationContext().getSystemService(WifiManager.class);
        thread.start();
        handler = new Handler(thread.getLooper());
        handler.post(this::start);
    }

    private final ConnectivityManager.NetworkCallback wifiCallback = new ConnectivityManager.NetworkCallback() {
        @Override public void onAvailable(Network network) {
            record("wifi available network=" + network);
        }

        @Override public void onLost(Network network) {
            record("wifi lost network=" + network);
        }

        @Override public void onLinkPropertiesChanged(Network network, LinkProperties properties) {
            record("wifi link network=" + network + " interface=" + properties.getInterfaceName()
                    + " addresses=" + properties.getLinkAddresses());
        }
    };

    private final ConnectivityManager.NetworkCallback defaultCallback = new ConnectivityManager.NetworkCallback() {
        private String lastTransport;

        @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) {
            String transport = caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN) ? "vpn"
                    : caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ? "wifi"
                    : caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) ? "cellular" : "other";
            String state = "default network=" + network + " transport=" + transport
                    + " validated=" + caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED);
            if (!state.equals(lastTransport)) record(state);
            lastTransport = state;
        }

        @Override public void onLost(Network network) {
            record("default lost network=" + network);
            lastTransport = null;
        }
    };

    private final Runnable sample = new Runnable() {
        @Override public void run() {
            sampleWifi();
            handler.postDelayed(this, 2000);
        }
    };

    private void start() {
        record("diagnostics started");
        if (connectivity != null) {
            try {
                connectivity.registerNetworkCallback(new NetworkRequest.Builder()
                        .addTransportType(NetworkCapabilities.TRANSPORT_WIFI).build(), wifiCallback, handler);
                watchingWifi = true;
                connectivity.registerDefaultNetworkCallback(defaultCallback, handler);
                watchingDefault = true;
            } catch (RuntimeException e) {
                record("network callback registration failed: " + e.getClass().getSimpleName());
            }
        }
        sample.run();
    }

    @SuppressWarnings("deprecation")
    private void sampleWifi() {
        if (wifi == null) return;
        try {
            WifiInfo info = wifi.getConnectionInfo();
            if (info == null) return;
            String bssid = info.getBSSID();
            String ap = bssid == null || bssid.equals("02:00:00:00:00:00") ? "unavailable"
                    : Integer.toString(accessPoints.computeIfAbsent(bssid, unused -> accessPoints.size() + 1));
            String state = "wifi state=" + info.getSupplicantState() + " ap=" + ap + " mhz=" + info.getFrequency();
            int rssi = info.getRssi();
            if (!state.equals(lastWifi) || Math.abs(rssi - lastRssi) >= 8) {
                record(state + " rssi_dbm=" + rssi + " link_mbps=" + info.getLinkSpeed());
                lastWifi = state;
                lastRssi = rssi;
            }
        } catch (RuntimeException e) {
            if (lastWifi == null) record("Wi-Fi status unavailable: " + e.getClass().getSimpleName());
            lastWifi = "unavailable";
        }
    }

    private void record(String event) {
        nativeRecord(directory, event);
    }

    void activity(String state) {
        handler.post(() -> record("activity " + state));
    }

    void close() {
        handler.post(() -> {
            if (watchingWifi) connectivity.unregisterNetworkCallback(wifiCallback);
            if (watchingDefault) connectivity.unregisterNetworkCallback(defaultCallback);
            handler.removeCallbacks(sample);
            record("diagnostics stopped");
            thread.quitSafely();
        });
    }
}
