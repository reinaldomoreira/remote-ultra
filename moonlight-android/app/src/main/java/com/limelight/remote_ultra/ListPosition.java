package com.limelight.remote_ultra;

import android.app.Activity;
import android.view.View;
import android.widget.AbsListView;

import com.limelight.AppView;

/** Keeps a list where it was scrolled to when a rotation or a fold makes it, or its whole screen, anew. UI thread. */
final class ListPosition {
    // Of the last list that went away, until its successor has it. Static: the activity may be a new one
    private static String savedScreen;
    private static int savedItem;

    private ListPosition() {
    }

    /** The list with this id, once the fragment on its way is there. */
    static void keep(Activity activity, int id) {
        activity.getWindow().getDecorView().post(() -> {
            AbsListView list = activity.findViewById(id);
            if (list != null) {
                keep(activity, list);
            }
        });
    }

    static void keep(Activity activity, AbsListView list) {
        String screen = activity.getClass().getName() + activity.getIntent().getStringExtra(AppView.UUID_EXTRA); // each computer has its own app list
        list.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            @Override
            public void onViewAttachedToWindow(View view) {
            }

            @Override
            public void onViewDetachedFromWindow(View view) {
                if (activity.isFinishing()) {
                    if (screen.equals(savedScreen)) {
                        savedScreen = null;
                    }
                }
                else if (!screen.equals(savedScreen)) { // else this list went away before it was filled
                    savedItem = item(list, place(list));
                    savedScreen = savedItem > 0 ? screen : null;
                }
            }
        });
        // What waits for an item that is gone must not move the list later
        list.setOnScrollListener(new AbsListView.OnScrollListener() {
            @Override
            public void onScrollStateChanged(AbsListView view, int state) {
                if (state == SCROLL_STATE_TOUCH_SCROLL && screen.equals(savedScreen)) {
                    savedScreen = null;
                }
            }

            @Override
            public void onScroll(AbsListView view, int first, int visible, int total) {
            }
        });
        // Also runs when items arrive
        list.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
            if (screen.equals(savedScreen)) {
                list.post(() -> restore(screen, list));
            }
        });
        if (list.isLaidOut() && screen.equals(savedScreen)) {
            restore(screen, list);
        }
    }

    private static void restore(String screen, AbsListView list) {
        if (!screen.equals(savedScreen) || !list.isAttachedToWindow()) {
            return;
        }
        for (int position = 0; position < list.getCount(); position++) {
            if (item(list, position) == savedItem) {
                savedScreen = null;
                layOut(list);
                list.setSelection(position);
                layOut(list);
                return;
            }
        }
    }

    // Now, as a layout that also has new items to handle ignores the selection of a list in touch mode: they go before it
    private static void layOut(AbsListView list) {
        list.forceLayout();
        list.measure(View.MeasureSpec.makeMeasureSpec(list.getWidth(), View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(list.getHeight(), View.MeasureSpec.EXACTLY));
        list.layout(list.getLeft(), list.getTop(), list.getRight(), list.getBottom());
    }

    // With a keyboard, the item selected: when its height changes, a list centers that one, so the first on screen would sink at each restore
    private static int place(AbsListView list) {
        int selected = list.getSelectedItemPosition();
        boolean visible = selected >= list.getFirstVisiblePosition() && selected <= list.getLastVisiblePosition();
        return visible ? selected : list.getFirstVisiblePosition();
    }

    // The place of an app in its list depends on the number of columns
    private static int item(AbsListView list, int position) {
        return list.getAdapter() instanceof MonitorSections ? ((MonitorSections) list.getAdapter()).appFrom(position) : position;
    }
}
