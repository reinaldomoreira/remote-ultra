package com.limelight.remote_ultra;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;

/** Where the account is kept: a file that is replaced whole, in a folder that no backup of Android takes. */
final class AccountFile implements Account.Store {
    private final File file;
    private final File next;

    AccountFile(File folder) {
        file = new File(folder, "remote_ultra_account.json");
        next = new File(folder, "remote_ultra_account.new");
    }

    @Override
    public byte[] read() throws IOException {
        if (!file.exists()) {
            return null;
        }
        byte[] bytes = new byte[(int) file.length()];
        try (DataInputStream in = new DataInputStream(new FileInputStream(file))) {
            in.readFully(bytes);
        }
        return bytes;
    }

    @Override
    public void write(byte[] bytes) throws IOException {
        try {
            try (FileOutputStream out = new FileOutputStream(next)) {
                out.write(bytes);
                out.getFD().sync(); // or a crash could leave an empty file under the name
            }
            if (!next.renameTo(file)) {
                throw new IOException("Not replaced");
            }
        } finally {
            next.delete(); // what a failure left
        }
    }

    @Override
    public void erase() throws IOException {
        next.delete();
        if (!file.delete() && file.exists()) {
            throw new IOException("Not deleted");
        }
    }
}
