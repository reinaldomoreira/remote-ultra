package com.limelight.remote_ultra;

import android.annotation.TargetApi;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.ColorSpace;
import android.graphics.ImageDecoder;
import android.net.Uri;
import android.os.Build;
import android.os.PersistableBundle;
import android.preference.PreferenceManager;

import com.limelight.Game;
import com.limelight.LimeLog;
import com.limelight.binding.PlatformBinding;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvHTTP;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.concurrent.Callable;

/**
 * Shares the clipboard with the host while the stream is in front. Android lets only the window with the focus read it,
 * and from 12 on tells the user of every read, so the content is read only when it is new and may leave.
 */
@TargetApi(Build.VERSION_CODES.P) // onConnected() starts nothing below that
public class Clipboard implements ClipboardManager.OnPrimaryClipChangedListener, ClipboardWorker.Listener {
    private static final String SETTING = "remote_ultra_clipboard";
    private static final String SENT = "remote_ultra_clipboard_sent"; // host to the time of the last copy it received
    private static final String MARKER = "application/x-remote-ultra"; // carried by everything we write

    private static final int MAX_TEXT_LENGTH = 1024 * 1024; // more never fits into one call to Android

    private final GameHooks hooks;

    // Null while nothing is shared. All of these belong to the UI thread.
    private ClipboardWorker worker;
    private ClipboardManager manager;
    private String host;
    private boolean ready;
    private boolean focused;
    private long lastSeen; // when what we last looked at was copied
    private Arrival arrived; // not yet known to be in the clipboard
    private long triedAt; // when it was last written, whether Android took it or not

    /** From the host: a text or else a PNG. at: when it was announced. */
    private record Arrival(String text, byte[] png, long at) {}

    Clipboard(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onConnected() {
        Game game = hooks.game;
        Intent intent = game.getIntent();
        byte[] cert = intent.getByteArrayExtra(Game.EXTRA_SERVER_CERT);
        // Without a certificate the host was paired through a public CA: nothing here to recognize it by
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.P || worker != null || cert == null ||
                !PreferenceManager.getDefaultSharedPreferences(game).getBoolean(SETTING, true)) {
            return;
        }

        Context context = game.getApplicationContext();
        host = String.valueOf(intent.getStringExtra(Game.EXTRA_PC_UUID));
        lastSeen = sentTimes().getLong(host, 0);
        manager = (ClipboardManager) game.getSystemService(Context.CLIPBOARD_SERVICE);
        manager.addPrimaryClipChangedListener(this);
        worker = new ClipboardWorker(() -> {
            X509Certificate hostCert = (X509Certificate) CertificateFactory.getInstance("X.509")
                    .generateCertificate(new ByteArrayInputStream(cert));
            NvHTTP http = new NvHTTP(
                    new ComputerDetails.AddressTuple(intent.getStringExtra(Game.EXTRA_HOST),
                            intent.getIntExtra(Game.EXTRA_PORT, NvHTTP.DEFAULT_HTTP_PORT)),
                    intent.getIntExtra(Game.EXTRA_HTTPS_PORT, 0), intent.getStringExtra(Game.EXTRA_UNIQUEID),
                    hostCert, PlatformBinding.getCryptoProvider(context));
            return new ClipboardWorker.Host(http::getPinnedClient, http.getHttpsUrl(true), hostCert);
        }, hooks.conn.getRiKey().getEncoded(), this);
        worker.start();
    }

    void onStop() {
        if (worker != null) {
            worker.stop();
            worker = null;
            manager.removePrimaryClipChangedListener(this);
            arrived = null;
            ready = false;
        }
    }

    void onWindowFocusChanged(boolean hasFocus) {
        focused = hasFocus;
        if (hasFocus && worker != null) {
            write();
            share();
        }
    }

    @Override
    public void onPrimaryClipChanged() {
        share();
    }

    @Override
    public void onReady() {
        hooks.game.runOnUiThread(() -> {
            ready = worker != null;
            share();
        });
    }

    @Override
    public void onReceived(ClipboardWorker.Item item, long at) {
        Arrival arrival;
        try {
            if (item.isText()) {
                String text = new String(item.body(), StandardCharsets.UTF_8);
                if (text.length() > MAX_TEXT_LENGTH) {
                    LimeLog.warning("Clipboard text from the host is more than Android takes");
                    return;
                }
                arrival = new Arrival(text, null, at);
            } else {
                // Drawn anew, so that no other app ever decodes what the host sent
                arrival = new Arrival(null, toPng(item.body()).body(), at);
            }
        } catch (IOException | RuntimeException e) {
            LimeLog.warning("Clipboard image from the host not usable: " + e.getClass().getSimpleName());
            return;
        }
        hooks.game.runOnUiThread(() -> {
            if (worker != null) {
                arrived = arrival;
                triedAt = Long.MAX_VALUE;
                write();
            }
        });
    }

    @Override
    public void onSent(long change) {
        sentTimes().edit().putLong(host, change).apply();
    }

    private SharedPreferences sentTimes() {
        return hooks.game.getSharedPreferences(SENT, Context.MODE_PRIVATE);
    }

    /** Puts what arrived into the clipboard. Without the focus Android may ignore that, so it runs again with it. */
    private void write() {
        if (arrived == null) {
            return;
        }

        // Null without the focus. Nothing to do when the item got there already, or the user copied something since.
        ClipDescription current = manager.getPrimaryClipDescription();
        if (current == null || current.getTimestamp() < (current.hasMimeType(MARKER) ? triedAt : arrived.at)) {
            ClipData.Item content;
            if (arrived.text != null) {
                ClipboardImageProvider.clear();
                content = new ClipData.Item(arrived.text);
            } else {
                content = new ClipData.Item(ClipboardImageProvider.publish(hooks.game, arrived.png));
            }
            String type = arrived.text != null ? ClipDescription.MIMETYPE_TEXT_PLAIN : ClipboardWorker.PNG_TYPE;
            triedAt = System.currentTimeMillis();
            try {
                manager.setPrimaryClip(new ClipData(new ClipDescription("", new String[] {type, MARKER}), content));
            } catch (RuntimeException e) {
                // Android's limit depends on the characters, from half a million up to MAX_TEXT_LENGTH
                LimeLog.warning("Clipboard item from the host not written: " + e.getClass().getSimpleName());
                arrived = null;
            }
        }
        if (focused) {
            arrived = null;
        }
    }

    /** Sends what the user copied, if it is new and may leave. */
    private void share() {
        if (worker == null || worker.isStopped() || !ready || !focused) {
            return;
        }

        try {
            // The description alone does not count as a read
            ClipDescription description = manager.getPrimaryClipDescription();
            if (description == null || description.getTimestamp() == lastSeen) {
                return;
            }
            lastSeen = description.getTimestamp();
            if (description.hasMimeType(MARKER)) {
                return;
            }
            ClipboardImageProvider.clear();
            if (isSensitive(description)) {
                return;
            }
            ClipData clip = manager.getPrimaryClip();
            // Checked again: it may have changed in between
            if (clip == null || clip.getDescription().hasMimeType(MARKER) || isSensitive(clip.getDescription())) {
                return;
            }
            lastSeen = clip.getDescription().getTimestamp();
            Callable<ClipboardWorker.Item> content = read(clip, hooks.game.getContentResolver());
            if (content != null) {
                worker.send(content, lastSeen);
            }
        } catch (RuntimeException e) {
            LimeLog.warning("Clipboard not readable: " + e.getClass().getSimpleName());
        }
    }

    private static boolean isSensitive(ClipDescription description) {
        PersistableBundle extras = description.getExtras();
        // Anything but a clear no counts as a yes. Apps set this on older versions of Android too.
        return extras != null && extras.containsKey(ClipDescription.EXTRA_IS_SENSITIVE) &&
                extras.getBoolean(ClipDescription.EXTRA_IS_SENSITIVE, true);
    }

    /** Text wins over an image, as on the desktop; null for anything else. */
    private static Callable<ClipboardWorker.Item> read(ClipData clip, ContentResolver resolver) {
        for (int i = 0; i < clip.getItemCount(); i++) {
            CharSequence text = clip.getItemAt(i).getText();
            if (text != null && text.length() > 0) {
                return () -> new ClipboardWorker.Item(ClipboardWorker.TEXT_TYPE,
                        text.toString().getBytes(StandardCharsets.UTF_8));
            }
        }
        Uri uri = clip.getItemCount() > 0 ? clip.getItemAt(0).getUri() : null;
        // A file: address could name one of our own files, which the app that copied it can't read
        if (uri == null || !ContentResolver.SCHEME_CONTENT.equals(uri.getScheme()) ||
                !clip.getDescription().hasMimeType("image/*")) {
            return null;
        }
        return () -> {
            try (InputStream in = resolver.openInputStream(uri)) {
                return toPng(readImage(in));
            }
        };
    }

    private static byte[] readImage(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[64 * 1024];
        for (int count; (count = in.read(buffer)) >= 0; ) {
            out.write(buffer, 0, count);
            if (out.size() > ClipboardWorker.MAX_BODY_BYTES) {
                throw new IOException("Image over the size limit");
            }
        }
        return out.toByteArray();
    }

    /**
     * Only the pixels, upright and in sRGB: neither a photo's location nor its color profile goes along. Made smaller
     * until it is within the limits.
     */
    private static ClipboardWorker.Item toPng(byte[] image) throws IOException {
        try {
            long pixels = ClipboardWorker.MAX_PIXELS;
            while (true) {
                long most = pixels;
                Bitmap bitmap = ImageDecoder.decodeBitmap(ImageDecoder.createSource(ByteBuffer.wrap(image)),
                        (decoder, info, source) -> {
                            int[] size = ClipboardWorker.fit(info.getSize().getWidth(), info.getSize().getHeight(), most);
                            decoder.setTargetSize(size[0], size[1]);
                            decoder.setAllocator(ImageDecoder.ALLOCATOR_SOFTWARE);
                            decoder.setTargetColorSpace(ColorSpace.get(ColorSpace.Named.SRGB));
                        });
                LimitedOutput png = new LimitedOutput();
                boolean encoded = bitmap.compress(Bitmap.CompressFormat.PNG, 100, png);
                pixels = (long) bitmap.getWidth() * bitmap.getHeight();
                bitmap.recycle();
                if (!encoded) {
                    throw new IOException("Image not encoded");
                }
                if (png.total <= ClipboardWorker.MAX_BODY_BYTES) {
                    return new ClipboardWorker.Item(ClipboardWorker.PNG_TYPE, png.toByteArray());
                }
                pixels = ClipboardWorker.fewerPixels(pixels, png.total);
            }
        } catch (OutOfMemoryError e) {
            throw new IOException("Not enough memory for the image");
        }
    }

    /** Counts everything, but keeps no more than may be sent. */
    private static class LimitedOutput extends ByteArrayOutputStream {
        long total;

        @Override
        public void write(byte[] bytes, int offset, int length) {
            total += length;
            if (total <= ClipboardWorker.MAX_BODY_BYTES) {
                super.write(bytes, offset, length);
            }
        }
    }
}
