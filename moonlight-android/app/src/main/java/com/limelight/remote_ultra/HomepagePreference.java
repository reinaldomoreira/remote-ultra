package com.limelight.remote_ultra;

import android.content.Context;
import android.preference.Preference;
import android.util.AttributeSet;

import com.limelight.BuildConfig;
import com.limelight.utils.HelpLauncher;

/** Opens a page of the product's homepage, whose address comes from packaging/brand.json. */
public class HomepagePreference extends Preference {
    private final String path;

    public HomepagePreference(Context context, AttributeSet attrs) {
        super(context, attrs);
        path = attrs.getAttributeValue(null, "path");
    }

    @Override
    public void onClick() {
        HelpLauncher.launchUrl(getContext(), BuildConfig.HOMEPAGE + path);
    }
}
