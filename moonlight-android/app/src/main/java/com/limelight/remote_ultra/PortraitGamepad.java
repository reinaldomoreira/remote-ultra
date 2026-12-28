package com.limelight.remote_ultra;

import static com.limelight.binding.input.virtual_controller.VirtualControllerElement.*;

import android.content.Context;
import android.util.DisplayMetrics;
import android.widget.FrameLayout;

/** The gamepad on an upright large screen: the lower part, with positions of its own. Elsewhere upstream places it. */
public final class PortraitGamepad {
    /** Added to upstream's ids, which are the keys of the saved positions, so that each orientation keeps its own. */
    private static final int PORTRAIT_IDS = 100;

    // The grid of upstream's 16:9 layout is 128 by 72
    private static final int COLUMNS = 96;
    private static final int ROWS = 72;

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
        int[] box = box(id, window.widthPixels, window.heightPixels);
        if (box != null) {
            params.setMargins(box[0], box[1], 0, 0);
            params.width = box[2];
            params.height = box[3];
        }
    }

    static int id(int upstreamId, boolean largeScreen, int width, int height) {
        // A square display counts as upright, also where Android takes its bars off the height
        return largeScreen && width * 10 <= height * 11 ? upstreamId + PORTRAIT_IDS : upstreamId;
    }

    /** Left, top, width and height; null leaves the element to upstream. */
    static int[] box(int id, int width, int height) {
        int[] cells = cells(id - PORTRAIT_IDS);
        if (cells == null) {
            return null;
        }
        float cell = Math.min((float) width / COLUMNS, (float) height / ROWS);
        // On a low, wide window the right half stays at the right edge
        float left = cells[0] < COLUMNS / 2 ? 0 : width - COLUMNS * cell;
        return new int[] {
                (int) (left + cells[0] * cell),
                (int) (height - ROWS * cell + cells[1] * cell),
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
