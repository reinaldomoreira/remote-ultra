package com.limelight.remote_ultra;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.UUID;

/**
 * Hands the image that came from the host to the app that pastes it. It lives in memory, so a paste after Android
 * ended our process finds nothing; that is the price of leaving nothing on disk.
 */
public class ClipboardImageProvider extends ContentProvider {
    private static final String COPY = "clipboard.png";

    private static byte[] image;
    private static String name;

    /** Replaces the image; its address is new each time, so that nobody allowed to read the last one can read this one. */
    static synchronized Uri publish(Context context, byte[] png) {
        image = png;
        name = UUID.randomUUID() + ".png";
        return Uri.parse("content://" + context.getPackageName() + ".clipboard/" + name);
    }

    static synchronized void clear() {
        image = null;
        name = null;
    }

    private static synchronized byte[] find(Uri uri) throws FileNotFoundException {
        if (name == null || !name.equals(uri.getLastPathSegment())) {
            throw new FileNotFoundException("No longer in the clipboard");
        }
        return image;
    }

    @Override
    public boolean onCreate() {
        copy().delete(); // should the process have ended inside openFile()
        return true;
    }

    private File copy() {
        return new File(getContext().getCacheDir(), COPY);
    }

    // The reader gets a file that is deleted already: unlike a pipe it can be read in any order, and Android frees it
    // when the reader is done.
    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) {
            throw new FileNotFoundException("Read only");
        }
        byte[] png = find(uri);
        synchronized (this) {
            File copy = copy();
            try (FileOutputStream out = new FileOutputStream(copy)) {
                out.write(png);
                return ParcelFileDescriptor.open(copy, ParcelFileDescriptor.MODE_READ_ONLY);
            } catch (IOException e) {
                throw new FileNotFoundException("No room for a copy of the image");
            } finally {
                copy.delete();
            }
        }
    }

    @Override
    public String getType(Uri uri) {
        return ClipboardWorker.PNG_TYPE;
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        String[] columns = projection != null ? projection
                : new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
        MatrixCursor cursor = new MatrixCursor(columns);
        try {
            int size = find(uri).length;
            MatrixCursor.RowBuilder row = cursor.newRow();
            for (String column : columns) {
                row.add(OpenableColumns.DISPLAY_NAME.equals(column) ? COPY
                        : OpenableColumns.SIZE.equals(column) ? size : null);
            }
        } catch (FileNotFoundException e) {
            // No row
        }
        return cursor;
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException();
    }
}
