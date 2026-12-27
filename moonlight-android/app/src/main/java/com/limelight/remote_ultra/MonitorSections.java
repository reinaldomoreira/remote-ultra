package com.limelight.remote_ultra;

import android.app.Activity;
import android.database.DataSetObserver;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.GridView;
import android.widget.TextView;

import com.limelight.AppView;
import com.limelight.R;
import com.limelight.grid.AppGridAdapter;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/** The app list with the monitors in rows of their own, under a heading. Without monitors it is the plain list. */
public final class MonitorSections extends BaseAdapter {
    // Cells that hold no app; the others hold their position in the app list
    static final int MONITORS_HEADING = -1;
    static final int APPS_HEADING = -2;
    static final int EMPTY_HEADING = -3;
    static final int EMPTY_TILE = -4;

    private static final int TYPE_APP = 0;
    private static final int TYPE_HEADING = 1;
    private static final int TYPE_EMPTY_TILE = 2;

    private final AppGridAdapter apps;
    private int columns = 1;
    private List<Integer> cells = new ArrayList<>();

    public MonitorSections(GridView grid, AppGridAdapter apps) {
        this.apps = apps;
        // The grid knows how many columns fit only once it has a size
        grid.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
            if (grid.getNumColumns() != columns) {
                columns = grid.getNumColumns();
                grid.post(apps::notifyDataSetChanged);
            }
        });
        ListPosition.keep((Activity) grid.getContext(), grid); // after the above: it needs the cells for these columns
    }

    static List<Integer> cells(int monitors, int count, int columns) {
        List<Integer> cells = new ArrayList<>();
        if (monitors > 0) {
            addHeading(cells, MONITORS_HEADING, columns);
            for (int i = 0; i < monitors; i++) {
                cells.add(i);
            }
            while (cells.size() % columns != 0) {
                cells.add(EMPTY_TILE);
            }
            if (count > monitors) {
                addHeading(cells, APPS_HEADING, columns);
            }
        }
        for (int i = monitors; i < count; i++) {
            cells.add(i);
        }
        return cells;
    }

    private static void addHeading(List<Integer> cells, int heading, int columns) {
        cells.add(heading);
        cells.addAll(Collections.nCopies(columns - 1, EMPTY_HEADING));
    }

    // The app list is the one that changes, so it also notifies the grid, which then asks for the count
    @Override
    public void registerDataSetObserver(DataSetObserver observer) {
        apps.registerDataSetObserver(observer);
    }

    @Override
    public void unregisterDataSetObserver(DataSetObserver observer) {
        apps.unregisterDataSetObserver(observer);
    }

    @Override
    public int getCount() {
        int monitors = 0;
        while (monitors < apps.getCount() && ((AppView.AppObject) apps.getItem(monitors)).app.isMonitor) {
            monitors++;
        }
        cells = cells(monitors, apps.getCount(), Math.max(1, columns));
        return cells.size();
    }

    /** The place in the app list of the first app from a cell on. */
    int appFrom(int position) {
        return appFrom(cells, position);
    }

    static int appFrom(List<Integer> cells, int position) {
        while (position < cells.size() && cells.get(position) < 0) {
            position++;
        }
        return position < cells.size() ? cells.get(position) : -1;
    }

    /** Null for a cell without an app. */
    @Override
    public Object getItem(int position) {
        return isEnabled(position) ? apps.getItem(cells.get(position)) : null;
    }

    @Override
    public long getItemId(int position) {
        return position;
    }

    @Override
    public boolean areAllItemsEnabled() {
        return false;
    }

    @Override
    public boolean isEnabled(int position) {
        return cells.get(position) >= 0;
    }

    @Override
    public int getViewTypeCount() {
        return 3;
    }

    @Override
    public int getItemViewType(int position) {
        int cell = cells.get(position);
        return cell >= 0 ? TYPE_APP : cell == EMPTY_TILE ? TYPE_EMPTY_TILE : TYPE_HEADING;
    }

    @Override
    public View getView(int position, View convertView, ViewGroup parent) {
        int cell = cells.get(position);
        if (cell >= 0) {
            return apps.getView(cell, convertView, parent);
        }
        if (cell == EMPTY_TILE) {
            // The grid takes the height of a row from its last cell, so this must be as high as a tile
            View tile = apps.getView(0, convertView, parent);
            tile.setVisibility(View.INVISIBLE);
            return tile;
        }
        TextView heading = (TextView) (convertView != null ? convertView :
                LayoutInflater.from(parent.getContext()).inflate(R.layout.remote_ultra_heading, parent, false));
        if (cell == EMPTY_HEADING) {
            heading.setText(null);
        }
        else {
            heading.setText(cell == MONITORS_HEADING ? R.string.remote_ultra_monitors : R.string.remote_ultra_apps);
        }
        return heading;
    }
}
