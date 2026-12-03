package com.mikanengine;

import android.app.Activity;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import java.io.ByteArrayInputStream;
import java.util.Collections;
import java.util.Locale;

// Offline project pages. There is deliberately no JavaScript native bridge.
// Every URL is answered locally, including rejected external requests.
final class BundledWebPage {
    private static final String ORIGIN = "https://mikan.invalid/";
    private final ViewGroup parent;
    private final LinearLayout overlay;
    private final WebView web;
    private final long session;
    private volatile boolean closed;
    private static native byte[] nativeReadAsset(String relativePath, long session);
    private static native void nativeCloseSession(long session);

    BundledWebPage(Activity activity, ViewGroup parent, String entry, long session) {
        this.parent = parent;
        this.session = session;
        overlay = new LinearLayout(activity);
        overlay.setOrientation(LinearLayout.VERTICAL);
        overlay.setBackgroundColor(Color.rgb(16, 24, 32));
        LinearLayout toolbar = new LinearLayout(activity);
        Button back = new Button(activity);
        back.setText("Back");
        back.setOnClickListener(v -> back());
        Button close = new Button(activity);
        close.setText("Close");
        close.setOnClickListener(v -> close());
        toolbar.addView(back, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));
        toolbar.addView(close, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));
        int height = Math.round(44 * activity.getResources().getDisplayMetrics().density);
        overlay.addView(toolbar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, height));
        web = new WebView(activity);
        WebSettings settings = web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setJavaScriptCanOpenWindowsAutomatically(false);
        settings.setSupportMultipleWindows(false);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        settings.setBlockNetworkLoads(true);
        if (Build.VERSION.SDK_INT >= 26) settings.setSafeBrowsingEnabled(false);
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                return !allowed(request.getUrl());
            }
            @Override public boolean shouldOverrideUrlLoading(WebView view, String url) {
                return !allowed(Uri.parse(url));
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                if (!"GET".equals(request.getMethod())) return response(null, "text/plain");
                return resource(request.getUrl());
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView view, String url) {
                return resource(Uri.parse(url));
            }
        });
        overlay.addView(web, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        parent.addView(overlay, new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        overlay.bringToFront();
        web.loadUrl(ORIGIN + Uri.encode(entry));
    }

    private static boolean allowed(Uri uri) {
        return "https".equals(uri.getScheme()) && "mikan.invalid".equals(uri.getHost()) && uri.getPort() == -1 && uri.getUserInfo() == null;
    }
    private WebResourceResponse resource(Uri uri) {
        if (closed || !allowed(uri)) return response(null, "text/plain");
        String path = uri.getPath();
        if (path == null || !path.startsWith("/")) return response(null, "text/plain");
        path = path.substring(1);
        return response(nativeReadAsset(path, session), mime(path));
    }
    private static String mime(String path) {
        String name = path.toLowerCase(Locale.ROOT);
        if (name.endsWith(".html") || name.endsWith(".htm")) return "text/html";
        if (name.endsWith(".js") || name.endsWith(".mjs")) return "application/javascript";
        if (name.endsWith(".css")) return "text/css";
        if (name.endsWith(".json")) return "application/json";
        if (name.endsWith(".png")) return "image/png";
        if (name.endsWith(".jpg") || name.endsWith(".jpeg")) return "image/jpeg";
        if (name.endsWith(".svg")) return "image/svg+xml";
        if (name.endsWith(".webp")) return "image/webp";
        if (name.endsWith(".woff2")) return "font/woff2";
        if (name.endsWith(".wasm")) return "application/wasm";
        return "application/octet-stream";
    }
    private static WebResourceResponse response(byte[] bytes, String mime) {
        boolean found = bytes != null;
        return new WebResourceResponse(mime, "UTF-8", found ? 200 : 404,
                found ? "OK" : "Not Found", Collections.singletonMap("Cache-Control", "no-store"),
                new ByteArrayInputStream(found ? bytes : new byte[0]));
    }
    boolean back() {
        if (closed) return false;
        if (web.canGoBack()) web.goBack();
        else close();
        return true;
    }
    void close() {
        if (closed) return;
        closed = true;
        web.stopLoading();
        parent.removeView(overlay);
        web.destroy();
        nativeCloseSession(session);
    }
}
