package com.limelight.remote_ultra;

import android.content.Context;
import android.os.Build;
import android.text.Editable;
import android.text.InputType;
import android.text.Selection;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;

/** The text field the on-screen keyboard believes it writes to. Android's own editing runs on it, and the host follows. */
final class TextConnection extends BaseInputConnection {
    private final View view;
    private final Keyboard keyboard;
    private final TextMirror mirror;
    private int batches;
    private boolean closed;

    TextConnection(View view, Keyboard keyboard, TextMirror mirror, EditorInfo info) {
        super(view, true);
        this.view = view;
        this.keyboard = keyboard;
        this.mirror = mirror;

        info.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE; // Enter stays Enter
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            info.inputType |= InputType.TYPE_TEXT_FLAG_AUTO_CORRECT;
            // We can't tell when a password is typed, so the keyboard must not learn from anything
            info.imeOptions = EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING;
        }
        else {
            info.inputType |= InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
        }
        // No copy of the text over the picture in landscape
        info.imeOptions |= EditorInfo.IME_ACTION_NONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        info.initialSelStart = info.initialSelEnd = 0;
    }

    /** The host's cursor is about to move by other means: whatever was typed is finished. */
    void restart() {
        if (!mirror.isEmpty()) {
            manager().restartInput(view);
        }
    }

    private InputMethodManager manager() {
        return (InputMethodManager) view.getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
    }

    private boolean sync() {
        if (batches > 0 || closed) {
            return true;
        }
        final Editable text = getEditable();
        final int cursor = Math.max(0, Selection.getSelectionEnd(text));
        if (keyboard.typed(this, mirror, text.toString(), cursor)) {
            manager().restartInput(view);
        }
        else {
            manager().updateSelection(view, Math.max(0, Selection.getSelectionStart(text)), cursor,
                    getComposingSpanStart(text), getComposingSpanEnd(text));
        }
        return true;
    }

    /** Android closes the old connection inside restartInput, and that ends a batch. */
    @Override
    public void closeConnection() {
        closed = true;
        super.closeConnection();
    }

    @Override
    public boolean beginBatchEdit() {
        batches++;
        return true;
    }

    /** Every change of the text ends here, because Android's own methods make a batch of it. */
    @Override
    public boolean endBatchEdit() {
        if (batches > 0) {
            batches--;
            sync();
        }
        return batches > 0;
    }

    @Override
    public boolean setSelection(int start, int end) {
        return super.setSelection(start, end) && sync();
    }

    @Override
    public boolean deleteSurroundingText(int before, int after) {
        if (before > 0 && Selection.getSelectionEnd(getEditable()) <= 0) {
            keyboard.tap(KeyMap.BACKSPACE); // of the text that was there before
        }
        return super.deleteSurroundingText(before, after);
    }

    @Override
    public boolean deleteSurroundingTextInCodePoints(int before, int after) {
        if (before > 0 && Selection.getSelectionEnd(getEditable()) <= 0) {
            keyboard.tap(KeyMap.BACKSPACE);
        }
        return super.deleteSurroundingTextInCodePoints(before, after);
    }

    @Override
    public boolean sendKeyEvent(KeyEvent event) {
        if (event.getKeyCode() != KeyEvent.KEYCODE_DEL) {
            // Not every keyboard sets the flag
            return super.sendKeyEvent(KeyEvent.changeFlags(event, event.getFlags() | KeyEvent.FLAG_SOFT_KEYBOARD));
        }
        if (event.getAction() == KeyEvent.ACTION_DOWN) {
            final Editable text = getEditable();
            final int end = Selection.getSelectionEnd(text);
            final int start = Selection.getSelectionStart(text);
            if (end <= 0 && start <= 0) {
                keyboard.tap(KeyMap.BACKSPACE);
            }
            else if (start != end) {
                text.delete(Math.min(start, end), Math.max(start, end));
            }
            else {
                text.delete(TextMirror.previous(text.toString(), end), end);
            }
            sync();
        }
        return true;
    }
}
