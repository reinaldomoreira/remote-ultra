package com.limelight.remote_ultra;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.os.PersistableBundle;
import android.util.Log;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Random;

/**
 * Another app beside the stream. Once it has the focus it copies, if told what, or else logs what is in the clipboard.
 * Extras: text, image (the size of a photo as JPEG: small or large), sensitive, id (starts the line in the log), stay (keeps the focus until Back).
 */
public class ClipboardPeer extends Activity {
    private static final String TAG = "ClipboardPeer";

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        if (!hasFocus || isFinishing()) {
            return;
        }
        if (!copy(this, getIntent())) {
            Log.i(TAG, getIntent().getStringExtra("id") + " " + paste());
        }
        if (!getIntent().getBooleanExtra("stay", false)) {
            finish();
        }
    }

    private static boolean copy(Context context, Intent intent) {
        ClipData clip;
        if (intent.hasExtra("text")) {
            clip = ClipData.newPlainText("", intent.getStringExtra("text"));
        } else if (intent.hasExtra("image")) {
            clip = new ClipData("", new String[] {"image/jpeg"},
                    new ClipData.Item(Uri.parse("content://com.limelight.remote_ultra.peer/" + intent.getStringExtra("image"))));
        } else {
            return false;
        }
        if (intent.getBooleanExtra("sensitive", false)) {
            PersistableBundle extras = new PersistableBundle();
            extras.putBoolean("android.content.extra.IS_SENSITIVE", true);
            clip.getDescription().setExtras(extras);
        }
        context.getSystemService(ClipboardManager.class).setPrimaryClip(clip);
        return true;
    }

    // "<when it was copied> <text>", or "<when> image <width>x<height> <color>"
    private String paste() {
        ClipData clip = getSystemService(ClipboardManager.class).getPrimaryClip();
        if (clip == null) {
            return "0 nothing";
        }
        ClipDescription description = clip.getDescription();
        Uri uri = clip.getItemAt(0).getUri();
        if (uri == null) {
            return description.getTimestamp() + " " + clip.getItemAt(0).getText();
        }
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            Bitmap bitmap = BitmapFactory.decodeStream(in);
            return description.getTimestamp() + " image " + bitmap.getWidth() + "x" + bitmap.getHeight() + " " +
                    Integer.toHexString(bitmap.getPixel(1, 1));
        } catch (IOException | RuntimeException e) {
            return description.getTimestamp() + " unreadable image: " + e;
        }
    }

    /** Copies without taking the focus from the stream. */
    public static class Copier extends BroadcastReceiver {
        @Override
        public void onReceive(Context context, Intent intent) {
            copy(context, intent);
        }
    }

    /** One photo, readable only for whom Android grants it. */
    public static class Photos extends ContentProvider {
        @Override
        public boolean onCreate() {
            return true;
        }

        @Override
        public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
            File file = new File(getContext().getCacheDir(), "photo.jpg");
            try (FileOutputStream out = new FileOutputStream(file)) {
                boolean large = "large".equals(uri.getLastPathSegment());
                Bitmap bitmap = Bitmap.createBitmap(large ? 4000 : 64, large ? 3000 : 48, Bitmap.Config.ARGB_8888);
                bitmap.eraseColor(0xffc06020);
                if (large) {
                    // Noise, which no PNG makes small
                    Random random = new Random(1);
                    int[] row = new int[bitmap.getWidth()];
                    for (int y = 0; y < bitmap.getHeight(); y++) {
                        for (int x = 0; x < row.length; x++) {
                            row[x] = random.nextInt() | 0xff000000;
                        }
                        bitmap.setPixels(row, 0, row.length, 0, y, row.length, 1);
                    }
                }
                bitmap.compress(Bitmap.CompressFormat.JPEG, large ? 50 : 90, out);
            } catch (IOException e) {
                throw new FileNotFoundException(e.toString());
            }
            return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY);
        }

        @Override
        public String getType(Uri uri) {
            return "image/jpeg";
        }

        @Override
        public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) {
            return null;
        }

        @Override
        public Uri insert(Uri uri, ContentValues values) {
            return null;
        }

        @Override
        public int update(Uri uri, ContentValues values, String selection, String[] args) {
            return 0;
        }

        @Override
        public int delete(Uri uri, String selection, String[] args) {
            return 0;
        }
    }
}
