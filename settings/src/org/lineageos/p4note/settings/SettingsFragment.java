/*
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.p4note.settings;

import android.app.ActivityManager;
import android.os.Bundle;
import android.os.SystemProperties;
import android.text.InputFilter;
import android.widget.Toast;

import androidx.preference.EditTextPreference;
import androidx.preference.Preference;
import androidx.preference.PreferenceFragmentCompat;
import androidx.preference.SwitchPreference;

import java.nio.charset.StandardCharsets;

/**
 * The preferences only set system properties. p4note-settings.rc reacts to
 * them and runs p4note-chrome-cmdline.sh, which writes or removes
 * /data/local/tmp/chrome-command-line.
 */
public class SettingsFragment extends PreferenceFragmentCompat
        implements Preference.OnPreferenceChangeListener {

    private static final String KEY_CHROME_CMDLINE_ENABLED = "chrome_cmdline_enabled";
    private static final String KEY_CHROME_CMDLINE = "chrome_cmdline";

    private static final String PROP_CHROME_CMDLINE_ENABLED =
            "persist.sys.p4note.chrome_cmdline_enabled";
    private static final String PROP_CHROME_CMDLINE = "persist.sys.p4note.chrome_cmdline";

    // Keep in sync with p4note-chrome-cmdline.sh
    private static final String DEFAULT_CHROME_CMDLINE = "--disable-es3-gl-context";

    // PROP_VALUE_MAX - 1
    private static final int MAX_PROP_LENGTH = 91;

    private static final String CHROME_PACKAGE = "com.android.chrome";

    private EditTextPreference mChromeCmdline;

    @Override
    public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
        addPreferencesFromResource(R.xml.p4note_settings);

        SwitchPreference enabled = findPreference(KEY_CHROME_CMDLINE_ENABLED);
        enabled.setChecked(SystemProperties.getBoolean(PROP_CHROME_CMDLINE_ENABLED, true));
        enabled.setOnPreferenceChangeListener(this);

        mChromeCmdline = findPreference(KEY_CHROME_CMDLINE);
        mChromeCmdline.setOnBindEditTextListener(editText -> {
            editText.setSingleLine(true);
            editText.setFilters(new InputFilter[] {
                    new InputFilter.LengthFilter(MAX_PROP_LENGTH) });
            editText.setSelection(editText.getText().length());
        });
        mChromeCmdline.setOnPreferenceChangeListener(this);
        updateChromeCmdline();
    }

    @Override
    public boolean onPreferenceChange(Preference preference, Object newValue) {
        switch (preference.getKey()) {
            case KEY_CHROME_CMDLINE_ENABLED:
                SystemProperties.set(PROP_CHROME_CMDLINE_ENABLED, (Boolean) newValue ? "1" : "0");
                restartChrome();
                return true;
            case KEY_CHROME_CMDLINE:
                String flags = ((String) newValue).trim();
                if (flags.getBytes(StandardCharsets.UTF_8).length > MAX_PROP_LENGTH) {
                    Toast.makeText(getContext(),
                            getString(R.string.chrome_cmdline_too_long, MAX_PROP_LENGTH),
                            Toast.LENGTH_LONG).show();
                    return false;
                }
                // An empty property selects the default
                SystemProperties.set(PROP_CHROME_CMDLINE, flags);
                updateChromeCmdline();
                restartChrome();
                // The preference is not persistent, updateChromeCmdline() has set the text
                return false;
            default:
                return false;
        }
    }

    private void updateChromeCmdline() {
        String flags = SystemProperties.get(PROP_CHROME_CMDLINE, DEFAULT_CHROME_CMDLINE);
        mChromeCmdline.setText(flags);
        mChromeCmdline.setSummary(flags);
    }

    /** Chrome reads the command line file only when its process starts. */
    private void restartChrome() {
        getContext().getSystemService(ActivityManager.class).forceStopPackage(CHROME_PACKAGE);
    }
}
