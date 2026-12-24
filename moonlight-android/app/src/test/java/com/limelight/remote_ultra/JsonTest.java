package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import org.junit.Test;

import java.nio.charset.StandardCharsets;

public class JsonTest {
    private static Json parse(String text) {
        return Json.parse(text.getBytes(StandardCharsets.UTF_8));
    }

    private static void assertRefused(byte[] text) {
        try {
            Json.parse(text);
        } catch (AccountFormat.Refusal refusal) {
            assertEquals("malformed", refusal.code);
            return;
        }
        fail("accepted " + new String(text, StandardCharsets.UTF_8));
    }

    @Test
    public void everyKindOfValue_isReadAndWrittenAgain() {
        String text = "{\"a\":[1,-20,1.5,true,false,null,{},[]],\"b\":{\"\u00e9\ud83d\ude00\":\"\\\"\\\\\\u000a\"}}";
        Json object = parse(" " + text.replace(",", " ,\n\t") + "\r\n");

        assertEquals(text, new String(object.write(), StandardCharsets.UTF_8));
        assertEquals(object, Json.parse(object.write()));
        assertEquals("/\b\f\n\r\tA\ud83d\ude00", parse("{\"a\":\"\\/\\b\\f\\n\\r\\t\\u0041\\uD83d\\ude00\"}").text("a"));
    }

    @Test
    public void whatIsNoJson_isRefused() {
        for (String text : new String[] {"", "{", "[]", "1", "{}x", "{} {}", "{'a':1}", "{a:1}", "{\"a\":1,}", "{,}", "{\"a\"}", "{\"a\":}",
                "{\"a\":01}", "{\"a\":+1}", "{\"a\":1.}", "{\"a\":.5}", "{\"a\":1e}", "{\"a\":-}", "{\"a\":NaN}", "{\"a\":Infinity}", "{\"a\":0x1}",
                "{\"a\":1e999}", "{\"a\":-1e999}", "{\"a\":[1,]}", "{\"a\":[1}", "{\"a\":tru}", "{\"a\":True}", "{\"a\":\"\n\"}", "{\"a\":\"\\x\"}",
                "{\"a\":\"\\u12g4\"}", "{\"a\":\"\\u123\"}", "{\"a\":\"}", "{\"a\":1/**/}", "{\"a\":1}//", "\ufeff{}", "{\"a\":1;\"b\":2}", "{\"a\"=1}"}) {
            assertRefused(text.getBytes(StandardCharsets.UTF_8));
        }
    }

    @Test
    public void halfASurrogatePair_isRefusedAnywhere() {
        for (String text : new String[] {"{\"x\":\"\\ud800\"}", "{\"x\":[{\"y\":\"\\udc00a\"}]}", "{\"\\ud800\":1}", "{\"x\":\"\\udc00\\ud800\"}"}) {
            assertRefused(text.getBytes(StandardCharsets.UTF_8));
        }
    }

    @Test
    public void bytesThatAreNoUtf8_areRefused() {
        for (int[] wrong : new int[][] {{0xff}, {0xc0, 0xaf}, {0xed, 0xa0, 0x80}, {0xc3}, {0xf5, 0x80, 0x80, 0x80}}) {
            byte[] text = "{\"a\":\"....\"}".getBytes(StandardCharsets.UTF_8);
            for (int i = 0; i < wrong.length; i++) {
                text[6 + i] = (byte) wrong[i];
            }
            assertRefused(text);
        }
    }

    @Test
    public void deepNesting_isRefusedWithoutExhaustingTheStack() {
        String open = "[".repeat(1023), close = "]".repeat(1023);
        assertEquals(1, parse("{\"a\":" + open + "1" + close + "}").size());
        assertRefused(("{\"a\":[" + open + close + "]}").getBytes(StandardCharsets.UTF_8));
        assertRefused(("{\"a\":" + "[".repeat(100000)).getBytes(StandardCharsets.UTF_8));
    }

    @Test
    public void wholeNumbers_areReadInAnyForm() {
        Json object = parse("{\"a\":7,\"b\":7.0,\"c\":70e-1,\"d\":7.5,\"e\":\"7\",\"f\":12345678901234567890}");

        for (String name : new String[] {"a", "b", "c"}) {
            assertEquals(7, object.number(name, -1));
        }
        for (String name : new String[] {"d", "e", "f", "none"}) {
            assertEquals(-1, object.number(name, -1));
        }
        assertEquals(parse("{\"a\":7}"), Json.of("a", 7));
    }

    @Test
    public void otherTypes_areAsIfTheFieldWereMissing() {
        Json object = parse("{\"a\":1}");

        assertEquals("", object.text("a"));
        assertTrue(object.object("a").isEmpty() && object.list("a").isEmpty() && object.objects("a").isEmpty() && !object.flag("a"));
    }
}
