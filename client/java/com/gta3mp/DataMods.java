package com.gta3mp;

import android.app.Activity;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Installs the bundled data files (assets/gta3mp/) into the game's data folder
 * before the game reads them: "GTA 4 driving style" handling.cfg (Bill
 * Henderson) with the Kuruma police/taxi lines and carcols.dat (N4SPEED).
 * The game's own files are kept as *.orig and put back when switched off.
 */
final class DataMods {
    static final String[] FILES = {"handling.cfg", "carcols.dat"};

    private DataMods() { }

    static void apply(Activity a, boolean on) {
        File dir = new File(a.getExternalFilesDir(null), "GTA3/data");
        if (!dir.isDirectory()) return;            // game data not where the mods expect it
        for (String name : FILES) {
            try {
                File f = new File(dir, name), orig = new File(dir, name + ".orig");
                if (on) {
                    if (f.exists() && !orig.exists()) copy(new FileInputStream(f), orig);
                    copy(a.getAssets().open("gta3mp/" + name), f);
                } else if (orig.exists()) {
                    copy(new FileInputStream(orig), f);
                }
            } catch (Throwable t) { }
        }
    }

    static void copy(InputStream in, File to) throws java.io.IOException {
        try {
            OutputStream out = new FileOutputStream(to);
            try {
                byte[] b = new byte[16384];
                int n;
                while ((n = in.read(b)) > 0) out.write(b, 0, n);
            } finally {
                out.close();
            }
        } finally {
            in.close();
        }
    }
}
