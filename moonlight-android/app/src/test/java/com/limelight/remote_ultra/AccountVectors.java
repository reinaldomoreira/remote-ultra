package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.List;

/** The cases of tooling/account-vectors, which host, clients and mailbox must all pass. */
final class AccountVectors {
    interface Check {
        void run(Json row) throws Exception;
    }

    private AccountVectors() {}

    static Json read(String file) {
        try {
            return Json.parse(Files.readAllBytes(Paths.get("../../tooling/account-vectors", file + ".json"))); // from moonlight-android/app
        } catch (IOException e) {
            throw new RuntimeException(e);
        }
    }

    /** Each row is right with its values, or refused with its error. */
    static void each(String file, String table, Check check) {
        List<Json> rows = read(file).objects(table);
        assertFalse(rows.isEmpty());
        for (int i = 0; i < rows.size(); i++) {
            Json row = rows.get(i);
            String error = "", name = table + " " + (i + 1) + " " + row.text("name");
            try {
                check.run(row);
            } catch (AccountFormat.Refusal refusal) {
                error = refusal.code;
            } catch (Exception | AssertionError e) {
                throw new AssertionError(name + ": " + e.getMessage(), e);
            }
            assertEquals(name, row.text("error"), error);
        }
    }

    static byte[] bytes(Json row, String field) {
        return AccountFormat.raw(row.text(field));
    }

    static byte[] utf8(Json row, String field) {
        return row.text(field).getBytes(StandardCharsets.UTF_8);
    }

    static byte[] envelopeOf(Json row) {
        byte[] envelope = bytes(row, "envelope");
        return Arrays.copyOf(envelope, envelope.length + (int) row.number("zeros", 0));
    }

    record Recovered(String code, String id, byte[] to) {}

    /** What a host answers to someone who recovers. account: the key it trusts. */
    static Recovered recoveryReceive(byte[] device, String account, byte[] list, byte[] envelope) {
        Json own = AccountFormat.deviceOf(AccountFormat.readList(list), AccountFormat.hex(AccountFormat.publicOf(device)));
        Json message = Json.parse(AccountFormat.openShared(AccountFormat.RECOVERY,
                AccountFormat.recoveryKeys(AccountFormat.recoveryOf(own, device)).request(), envelope));
        if (!message.text("type").equals("recover") || !AccountFormat.isHex(message.get("id"), 16) || !AccountFormat.isHex(message.get("key"), 32) ||
                !AccountFormat.isHex(message.get("signature"), 64)) {
            throw new AccountFormat.Refusal("malformed");
        }
        byte[] to = bytes(message, "key");
        boolean right = AccountFormat.verify(AccountFormat.raw(account), bytes(message, "signature"), "recover", bytes(message, "id"), to);
        return new Recovered(right ? "recovered" : "wrong_words", message.text("id"), to);
    }
}
