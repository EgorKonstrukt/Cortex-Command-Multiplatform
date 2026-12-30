package com.cortexcommand.android;

import android.content.pm.ApplicationInfo;
import android.os.Bundle;
import android.util.Log;

import org.libsdl.app.SDLActivity;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/**
 * Debug/test-only launcher that allows bounded command-line arguments to be supplied from
 * {@code Android/data/com.cortexcommand.android/files/harness_args.txt}.
 *
 * Release builds (non-debuggable) ignore the harness args file and behave identically to SDLActivity.
 */
public class CortexActivity extends SDLActivity {
    private static final String TAG = "CortexCommand";
    private static final String HARNESS_ARGS_FILE = "harness_args.txt";
    private static final int MAX_ARGS_BYTES = 16 * 1024;
    private static final int MAX_ARGS = 64;
    private static final int MAX_ARG_LENGTH = 512;

    private String[] mHarnessArguments = new String[0];

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        if (isDebuggableBuild()) {
            mHarnessArguments = loadHarnessArguments();
        }
        super.onCreate(savedInstanceState);
    }

    @Override
    protected String[] getArguments() {
        if (!isDebuggableBuild()) {
            return super.getArguments();
        }
        return mHarnessArguments != null ? mHarnessArguments : new String[0];
    }

    private boolean isDebuggableBuild() {
        return (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
    }

    private String[] loadHarnessArguments() {
        File externalFilesDir = getExternalFilesDir(null);
        if (externalFilesDir == null) {
            return new String[0];
        }
        File argsFile = new File(externalFilesDir, HARNESS_ARGS_FILE);
        if (!argsFile.isFile() || argsFile.length() <= 0 || argsFile.length() > MAX_ARGS_BYTES) {
            return new String[0];
        }
        try (InputStream input = new FileInputStream(argsFile); ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[1024];
            int total = 0;
            int read;
            while ((read = input.read(buffer)) != -1) {
                total += read;
                if (total > MAX_ARGS_BYTES) {
                    return new String[0];
                }
                output.write(buffer, 0, read);
            }
            return parseArguments(output.toString(StandardCharsets.UTF_8.name()));
        } catch (Exception e) {
            Log.w(TAG, "Failed to read harness arguments: " + e.getMessage());
            return new String[0];
        }
    }

    private static String[] parseArguments(String text) {
        java.util.ArrayList<String> args = new java.util.ArrayList<>();
        StringBuilder current = new StringBuilder();
        boolean inQuotes = false;
        boolean hasToken = false;

        for (int i = 0; i < text.length(); i++) {
            char c = text.charAt(i);
            if (c == '"') {
                inQuotes = !inQuotes;
                hasToken = true;
                continue;
            }
            if (!inQuotes && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
                if (hasToken) {
                    if (current.length() > MAX_ARG_LENGTH) {
                        return new String[0];
                    }
                    args.add(current.toString());
                    if (args.size() > MAX_ARGS) {
                        return new String[0];
                    }
                    current.setLength(0);
                    hasToken = false;
                }
                continue;
            }
            if (c < 0x20 || c > 0x7E) {
                return new String[0];
            }
            current.append(c);
            hasToken = true;
            if (current.length() > MAX_ARG_LENGTH) {
                return new String[0];
            }
        }
        if (inQuotes) {
            return new String[0];
        }
        if (hasToken) {
            if (current.length() > MAX_ARG_LENGTH) {
                return new String[0];
            }
            args.add(current.toString());
            if (args.size() > MAX_ARGS) {
                return new String[0];
            }
        }
        return args.toArray(new String[0]);
    }
}
