package com.limelight.remote_ultra;

import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * An object of JSON as docs/account-format.md, section 1, wants it. Not Android's org.json, which also takes what is no
 * JSON, half a surrogate pair among it, and changes the types that it is asked for: one device would accept what others refuse.
 * Values are String, Long, Double, Boolean, List, Json or null.
 */
final class Json extends LinkedHashMap<String, Object> {
    private static final int MAX_DEPTH = 1024; // as Qt's, in the desktop client

    Json() {}

    Json(Map<String, Object> other) {
        super(other);
    }

    /** Names and values in turns. */
    static Json of(Object... entries) {
        Json object = new Json();
        for (int i = 0; i < entries.length; i += 2) {
            object.put((String) entries[i], entries[i + 1]);
        }
        return object;
    }

    @Override
    public Object put(String name, Object value) {
        return super.put(name, value instanceof Integer number ? (Object) number.longValue() : value); // so that equal numbers are equal
    }

    /** Refuses anything but one object. */
    static Json parse(byte[] utf8) {
        try {
            Parser parser = new Parser(StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(utf8)).toString()); // strict
            Object value = parser.value(1);
            parser.skipSpace();
            if (parser.at == parser.text.length() && value instanceof Json object) {
                return object;
            }
        } catch (CharacterCodingException | StringIndexOutOfBoundsException | NumberFormatException e) {
            // refused below
        }
        throw new AccountFormat.Refusal("malformed");
    }

    byte[] write() {
        StringBuilder text = new StringBuilder();
        write(text, this);
        return text.toString().getBytes(StandardCharsets.UTF_8);
    }

    /** Empty if there is none or it is no text. */
    String text(String name) {
        return get(name) instanceof String text ? text : "";
    }

    /** otherwise: for what is no whole number. */
    long number(String name, long otherwise) {
        Object value = get(name);
        if (value instanceof Double real && real == Math.rint(real) && Math.abs(real) <= 1L << 53) {
            return real.longValue();
        }
        return value instanceof Long number ? number : otherwise;
    }

    boolean flag(String name) {
        return Boolean.TRUE.equals(get(name));
    }

    /** Empty if there is none. */
    Json object(String name) {
        return get(name) instanceof Json object ? object : new Json();
    }

    /** Empty if there is no list. */
    List<Object> list(String name) {
        return get(name) instanceof List<?> list ? new ArrayList<>(list) : new ArrayList<>();
    }

    /** The objects of a list, in a new one. */
    List<Json> objects(String name) {
        List<Json> objects = new ArrayList<>();
        for (Object entry : list(name)) {
            if (entry instanceof Json object) {
                objects.add(object);
            }
        }
        return objects;
    }

    private static void write(StringBuilder text, Object value) {
        if (value instanceof Map<?, ?> object) {
            char before = '{';
            for (Map.Entry<?, ?> entry : object.entrySet()) {
                text.append(before);
                write(text, entry.getKey());
                text.append(':');
                write(text, entry.getValue());
                before = ',';
            }
            text.append(object.isEmpty() ? "{}" : "}");
        }
        else if (value instanceof List<?> list) {
            char before = '[';
            for (Object entry : list) {
                text.append(before);
                write(text, entry);
                before = ',';
            }
            text.append(list.isEmpty() ? "[]" : "]");
        }
        else if (value instanceof String string) {
            text.append('"');
            for (int i = 0; i < string.length(); i++) {
                char c = string.charAt(i);
                if (c < ' ') {
                    text.append("\\u00").append(Character.forDigit(c >> 4, 16)).append(Character.forDigit(c & 15, 16));
                }
                else {
                    text.append(c == '"' || c == '\\' ? "\\" : "").append(c);
                }
            }
            text.append('"');
        }
        else {
            text.append(value); // a number, true, false or null
        }
    }

    private static final class Parser {
        final String text;
        int at;

        Parser(String text) {
            this.text = text;
        }

        void skipSpace() {
            while (at < text.length() && " \t\r\n".indexOf(text.charAt(at)) >= 0) {
                at++;
            }
        }

        /** The next character that is no space. */
        private char next() {
            skipSpace();
            return text.charAt(at++);
        }

        private Object value(int depth) {
            char first = next();
            expect(depth <= MAX_DEPTH || (first != '{' && first != '['));
            switch (first) {
                case '{':
                    return object(depth);
                case '[':
                    return list(depth);
                case '"':
                    return string();
                case 't':
                    return word("true", true);
                case 'f':
                    return word("false", false);
                case 'n':
                    return word("null", null);
                default:
                    at--;
                    return number();
            }
        }

        private Json object(int depth) {
            Json object = new Json();
            char c = next();
            if (c == '}') {
                return object;
            }
            while (true) {
                expect(c == '"');
                String name = string();
                expect(next() == ':');
                object.put(name, value(depth + 1));
                c = next();
                if (c == '}') {
                    return object;
                }
                expect(c == ',');
                c = next();
            }
        }

        private List<Object> list(int depth) {
            List<Object> list = new ArrayList<>();
            if (next() == ']') {
                return list;
            }
            at--;
            while (true) {
                list.add(value(depth + 1));
                char c = next();
                if (c == ']') {
                    return list;
                }
                expect(c == ',');
            }
        }

        private Object word(String word, Object value) {
            expect(text.startsWith(word, at - 1));
            at += word.length() - 1;
            return value;
        }

        private Object number() {
            int start = at;
            boolean whole = true;
            at += text.charAt(at) == '-' ? 1 : 0;
            int digits = digits();
            expect(digits == 1 || text.charAt(at - digits) != '0');
            if (at < text.length() && text.charAt(at) == '.') {
                whole = false;
                at++;
                digits();
            }
            if (at < text.length() && (text.charAt(at) | 0x20) == 'e') {
                whole = false;
                at++;
                at += text.charAt(at) == '-' || text.charAt(at) == '+' ? 1 : 0;
                digits();
            }
            String number = text.substring(start, at);
            if (whole && number.length() <= 18) {
                return Long.parseLong(number);
            }
            double value = Double.parseDouble(number);
            expect(!Double.isInfinite(value));
            return value;
        }

        private int digits() {
            int start = at;
            while (at < text.length() && text.charAt(at) >= '0' && text.charAt(at) <= '9') {
                at++;
            }
            expect(at > start);
            return at - start;
        }

        /** After its first quote. */
        private String string() {
            StringBuilder string = new StringBuilder();
            while (true) {
                char c = text.charAt(at++);
                if (c == '"') {
                    break;
                }
                expect(c >= ' ');
                string.append(c == '\\' ? escaped() : c);
            }
            for (int i = 0; i < string.length(); i++) {
                if (Character.isSurrogate(string.charAt(i))) {
                    expect(i + 1 < string.length() && Character.isSurrogatePair(string.charAt(i), string.charAt(i + 1)));
                    i++;
                }
            }
            return string.toString();
        }

        private char escaped() {
            char c = text.charAt(at++);
            if (c == 'u') {
                int code = 0;
                for (int i = 0; i < 4; i++) {
                    int digit = "0123456789abcdef".indexOf(text.charAt(at) | (text.charAt(at) >= 'A' ? 0x20 : 0));
                    expect(digit >= 0);
                    code = code << 4 | digit;
                    at++;
                }
                return (char) code;
            }
            int place = "\"\\/bfnrt".indexOf(c);
            expect(place >= 0);
            return "\"\\/\b\f\n\r\t".charAt(place);
        }

        private static void expect(boolean right) {
            if (!right) {
                throw new NumberFormatException();
            }
        }
    }
}
