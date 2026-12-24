package com.limelight.remote_ultra;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertThrows;

import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.File;
import java.io.IOException;

public class AccountFileTest {
    @Rule
    public final TemporaryFolder folder = new TemporaryFolder();

    private AccountFile file;

    @Before
    public void open() {
        file = new AccountFile(folder.getRoot());
    }

    @Test
    public void withoutAnAccount_thereIsNothingToRead() throws IOException {
        assertNull(file.read());
        file.erase();
    }

    @Test
    public void account_isReplacedWhole() throws IOException {
        file.write(new byte[] {1, 2, 3});
        file.write(new byte[] {4});

        assertArrayEquals(new byte[] {4}, new AccountFile(folder.getRoot()).read());
        assertEquals(1, folder.getRoot().list().length);
    }

    @Test
    public void erasedAccount_leavesNoFile() throws IOException {
        file.write(new byte[] {1});
        file.erase();

        assertNull(file.read());
        assertEquals(0, folder.getRoot().list().length);
    }

    @Test
    public void failedWrite_keepsTheOldAccount() throws IOException {
        file.write(new byte[] {1});
        folder.newFolder("remote_ultra_account.new", "not empty");

        assertThrows(IOException.class, () -> file.write(new byte[] {2}));
        assertArrayEquals(new byte[] {1}, file.read());
    }

    @Test
    public void unreadableAccount_isNotNone() {
        new File(folder.getRoot(), "remote_ultra_account.json").mkdir();

        assertThrows(IOException.class, file::read);
    }
}
