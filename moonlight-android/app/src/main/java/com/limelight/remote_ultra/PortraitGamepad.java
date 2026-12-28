package com.limelight.remote_ultra;

import static com.limelight.binding.input.virtual_controller.VirtualControllerElement.*;

import android.app.Activity;
import android.content.Context;
import android.graphics.Insets;
import android.os.Build;
import android.util.DisplayMetrics;
import android.view.WindowInsets;
import android.view.WindowMetrics;
import android.widget.FrameLayout;

/** The gamepad on an upright large screen: the lower part, with positions of its own. Elsewhere upstream places it. */
public final class PortraitGamepad {
    /**
     * Upstream's ids are the keys of the saved positions, which are in pixels. In portrait a multiple of this, made of the
     * window's size, is added to them, so that each size of window keeps its own. Fits an int up to 5242 pixels of width.
     */
    private static final int WINDOW_IDS = 100;

    // The grid of upstream's 16:9 layout is 128 by 72
    private static final int COLUMNS = 96;
    private static final int ROWS = 72; // less than any portrait window has

    private PortraitGamepad() {
    }

    /** The id for a new element, which also remembers for which orientation it was made. */
    public static int id(Context context, int upstreamId) {
        DisplayMetrics window = context.getResources().getDisplayMetrics();
        return id(upstreamId, LargeScreens.isLarge(context), window.widthPixels, window.heightPixels);
    }

    /** Moves an element that {@link #id} made for portrait; others stay where upstream put them. */
    public static void place(Context context, int id, FrameLayout.LayoutParams params) {
        DisplayMetrics window = context.getResources().getDisplayMetrics();
        int[] box = box(id, window.widthPixels, Math.min(window.heightPixels, bottom(context)));
        if (box != null) {
            params.setMargins(box[0], box[1], 0, 0);
            params.width = box[2];
            params.height = box[3];
        }
    }

    /** Where the bars of Android begin that stay over a window in split screen; the full screen has none. */
    private static int bottom(Context context) {
        // shortcut: before Android 11 a status bar pushes the lowest row out of a split screen, use the view's insets if it matters
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R || !((Activity) context).isInMultiWindowMode()) {
            return Integer.MAX_VALUE;
        }
        WindowMetrics window = ((Activity) context).getWindowManager().getCurrentWindowMetrics();
        Insets bars = window.getWindowInsets().getInsetsIgnoringVisibility(WindowInsets.Type.systemBars());
        // Until Android 15 Game's views start below the status bar there
        int above = Build.VERSION.SDK_INT < Build.VERSION_CODES.VANILLA_ICE_CREAM ? bars.top : 0;
        return window.getBounds().height() - bars.bottom - above;
    }

    static int id(int upstreamId, boolean largeScreen, int width, int height) {
        // A square display counts as upright, also where Android takes its bars off the height
        return largeScreen && width * 10 <= height * 11 ? upstreamId + WINDOW_IDS * (width * 4096 + height) : upstreamId;
    }

    /** Left, top, width and height; null leaves the element to upstream. */
    static int[] box(int id, int width, int bottom) {
        int[] cells = id < WINDOW_IDS ? null : cells(id % WINDOW_IDS);
        if (cells == null) {
            return null;
        }
        float cell = (float) width / COLUMNS;
        return new int[] {
                (int) (cells[0] * cell),
                (int) (bottom - ROWS * cell + cells[1] * cell),
                (int) (cells[2] * cell),
                (int) (cells[3] * cell),
        };
    }

    private static int[] cells(int upstreamId) {
        return switch (upstreamId) {
            case EID_LS -> new int[] {6, 4, 26, 26};
            case EID_LT -> new int[] {1, 31, 12, 9};
            case EID_LB -> new int[] {24, 31, 12, 9};
            case EID_DPAD -> new int[] {4, 41, 30, 30};
            case EID_Y -> new int[] {74, 1, 10, 10};
            case EID_X -> new int[] {64, 11, 10, 10};
            case EID_B -> new int[] {84, 11, 10, 10};
            case EID_A -> new int[] {74, 21, 10, 10};
            case EID_RB -> new int[] {60, 31, 12, 9};
            case EID_RT -> new int[] {83, 31, 12, 9};
            case EID_RS -> new int[] {66, 42, 26, 26};
            case EID_GDB -> new int[] {42, 53, 12, 8};
            case EID_BACK -> new int[] {35, 63, 12, 8};
            case EID_START -> new int[] {49, 63, 12, 8};
            // Only without the others
            case EID_LSB -> new int[] {1, 60, 12, 9};
            case EID_RSB -> new int[] {83, 60, 12, 9};
            default -> null;
        };
    }
}
