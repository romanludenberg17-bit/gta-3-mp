package com.gta3mp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.net.Inet4Address;
import java.net.InetAddress;

/**
 * GTA3MP Java side: connection dialog, chat button and the JNI bridge to
 * libgta3mp.so. Called from the patched com.rockstar.gta3.GTA3:
 *   GTA3.<clinit>  -> MP.loadNative()   (right after System.loadLibrary("R1"))
 *   GTA3.onCreate  -> MP.onCreate(this) (before return)
 *
 * Crash reporting: uncaught Java exceptions (any thread) and native signals
 * (libgta3mp crash.c) are written to gta3mp_crash.txt in the external files
 * dir; the next start shows it and offers a safe mode (no hooks).
 */
public final class MP {
    public static final String VERSION = "0.2.0";
    private static final String PREFS = "gta3mp";

    static native void nativeInit(String filesDir);
    static native int nativeConnect(String ip, int port, String nick);
    static native void nativeDisconnect();
    static native int nativeChat(String text);
    static native String nativeStatus();
    static native void nativeSetTextScale(float scale);
    static native int nativeIsSafeMode();
    static native int nativeGameRunning();
    static native void nativeSetFreeroam(int spawn);
    static native String nativePollUi();
    static native void nativeDialogResponse(int id, int button, int item, String text);
    static native String nativeChatLines();

    static TextView chatView, gameText;
    static Button menuButton;
    static boolean dialogOpen;
    static long gameTextUntil;
    static String lastChat = "";

    static boolean nativeOk;
    static String nativeError;

    static Activity act;
    static Handler ui;
    static Button chatButton;

    private MP() { }

    /** Guessed before a Context exists: <sdcard>/Android/data/com.rockstar.gta3/files */
    static File filesDir() {
        if (act != null) {
            File d = act.getExternalFilesDir(null);
            if (d != null) return d;
        }
        return new File(android.os.Environment.getExternalStorageDirectory(),
                "Android/data/com.rockstar.gta3/files");
    }

    static File crashFile() { return new File(filesDir(), "gta3mp_crash.txt"); }
    static File safeModeFile() { return new File(filesDir(), "gta3mp_safemode"); }

    /** Called from GTA3.<clinit>; never throws. */
    public static void loadNative() {
        installCrashHandler();
        try {
            System.loadLibrary("gta3mp");
            nativeOk = true;
        } catch (Throwable t) {
            nativeError = String.valueOf(t);
        }
    }

    static void installCrashHandler() {
        try {
            final Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
            Thread.setDefaultUncaughtExceptionHandler(new Thread.UncaughtExceptionHandler() {
                public void uncaughtException(Thread th, Throwable e) {
                    try {
                        StringWriter sw = new StringWriter();
                        PrintWriter pw = new PrintWriter(sw);
                        pw.println("GTA3MP " + VERSION + " Java crash in thread '" + th.getName() + "'");
                        pw.println(android.os.Build.MANUFACTURER + " " + android.os.Build.MODEL
                                + ", Android " + android.os.Build.VERSION.RELEASE
                                + " (API " + android.os.Build.VERSION.SDK_INT + ")");
                        e.printStackTrace(pw);
                        pw.flush();
                        byte[] data = sw.toString().getBytes("UTF-8");
                        File f = crashFile();
                        f.getParentFile().mkdirs();
                        writeQuietly(f, data);
                        writeQuietly(new File(android.os.Environment.getExternalStorageDirectory(),
                                "Download/gta3mp_crash.txt"), data);
                    } catch (Throwable ignored) { }
                    if (prev != null) prev.uncaughtException(th, e);
                }
            });
        } catch (Throwable ignored) { }
    }

    static void writeQuietly(File f, byte[] data) {
        try {
            FileOutputStream o = new FileOutputStream(f);
            o.write(data);
            o.close();
        } catch (Throwable ignored) { }
    }

    static String readFile(File f) {
        try {
            FileInputStream in = new FileInputStream(f);
            byte[] b = new byte[(int) Math.min(f.length(), 8000)];
            int n = in.read(b);
            in.close();
            return new String(b, 0, Math.max(n, 0), "UTF-8");
        } catch (Throwable t) {
            return null;
        }
    }

    public static void onCreate(Activity a) {
        try {
            act = a;
            ui = new Handler(Looper.getMainLooper());
            File dir = filesDir();
            if (nativeOk) {
                nativeInit(dir.getAbsolutePath());
                nativeSetTextScale(prefs().getFloat("text_scale", 1.0f));
            }
            // a pending crash report is shown at once (the game may die again quickly)
            ui.postDelayed(new Runnable() {
                public void run() {
                    try { startUi(); } catch (Throwable t) { }
                }
            }, crashFile().exists() ? 0 : 2500);
        } catch (Throwable t) {
            // never break the game because of the multiplayer layer
        }
    }

    static void startUi() {
        File cf = crashFile();
        String crash = cf.exists() ? readFile(cf) : null;
        if (crash != null) {
            File old = new File(filesDir(), "gta3mp_crash_prev.txt");
            old.delete();
            cf.renameTo(old);
            showCrashDialog(crash);
            return;
        }
        afterCrashCheck();
    }

    static void afterCrashCheck() {
        if (!nativeOk) {
            toast("GTA3MP: библиотека не загрузилась: " + nativeError);
            return;
        }
        if (nativeIsSafeMode() == 3) {
            toast("GTA3MP тест: библиотека и Java загружены, хуки отключены (сборка nohooks)");
            return;
        }
        if (nativeIsSafeMode() == 2) {
            toast("GTA3MP: этот запуск без мультиплеера (после вылета). Перезапустите игру, чтобы включить его.");
            return;
        }
        if (nativeIsSafeMode() == 1) {
            new AlertDialog.Builder(act)
                .setTitle("GTA3MP — безопасный режим")
                .setMessage("Мультиплеер отключён (хуки не установлены). Игра работает как оригинал.")
                .setPositiveButton("Включить мультиплеер (после перезапуска)", new DialogInterface.OnClickListener() {
                    public void onClick(DialogInterface d, int w) {
                        safeModeFile().delete();
                        toast("GTA3MP: перезапустите игру");
                    }
                })
                .setNegativeButton("Остаться", null)
                .show();
            return;
        }
        // Online mode remembered from last time: connect right away, without a dialog.
        // Free roam is armed before "New game", so the story intro never starts.
        final SharedPreferences p = prefs();
        final boolean auto = p.getInt("online", 0) == 1 && p.getString("host", "").length() > 0;
        if (auto) {
            goOnline(p.getString("host", ""), p.getInt("port", 7777), p.getString("nick", ""),
                    p.getInt("spawn", 1));
            toast("GTA3MP: онлайн, сервер " + p.getString("host", "") + ":" + p.getInt("port", 7777)
                    + ". Начните новую игру или загрузите сохранение. Настройки — долгое нажатие на «Чат».");
        }
        // No modal dialog while the game is loading (focus changes during loading are
        // risky): the first-time connect dialog appears once the player is in the world.
        // Long-press on "Чат" opens it at any time.
        ui.postDelayed(new Runnable() {
            boolean asked = auto;
            public void run() {
                try {
                    ensureChatButton();
                    ensureOverlay();
                    if (!asked && nativeGameRunning() != 0) {
                        asked = true;
                        showConnectDialog();
                    }
                } catch (Throwable t) { }
                ui.postDelayed(this, 1000);
            }
        }, 1500);
        ui.postDelayed(new Runnable() {
            public void run() {
                try { uiTick(); } catch (Throwable t) { }
                ui.postDelayed(this, 250);
            }
        }, 2000);
    }

    // ---------------------------------------------------------------- overlay
    static FrameLayout.LayoutParams lp(int gravity, int left, int top) {
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, gravity);
        p.leftMargin = left;
        p.topMargin = top;
        return p;
    }

    static TextView label(float size) {
        TextView t = new TextView(act);
        t.setTextSize(size);
        t.setTextColor(0xFFFFFFFF);
        t.setShadowLayer(3f, 1.5f, 1.5f, 0xFF000000);
        t.setClickable(false);
        t.setFocusable(false);
        return t;
    }

    /** chat (left, under the radar) and game text (centre); re-added if the game replaced the views */
    static void ensureOverlay() {
        if (chatView == null || chatView.getParent() == null) {
            chatView = label(13);
            chatView.setMaxLines(8);
            act.addContentView(chatView, lp(Gravity.TOP | Gravity.LEFT, 150, 330));
            lastChat = "";
        }
        if (gameText == null || gameText.getParent() == null) {
            gameText = label(24);
            gameText.setGravity(Gravity.CENTER);
            gameText.setVisibility(View.GONE);
            act.addContentView(gameText, lp(Gravity.CENTER, 0, 0));
        }
        if (menuButton == null || menuButton.getParent() == null) {
            menuButton = new Button(act);
            menuButton.setText("Меню");
            menuButton.setTextSize(12);
            menuButton.setBackgroundColor(0x80000000);
            menuButton.setTextColor(0xFFFFFFFF);
            menuButton.setOnClickListener(new View.OnClickListener() {
                public void onClick(View v) { nativeChat("/menu"); }
            });
            act.addContentView(menuButton, lp(Gravity.TOP | Gravity.CENTER_HORIZONTAL, 260, 0));
        }
    }

    static String esc(String s) {
        return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;");
    }

    static void uiTick() {
        if (act == null || act.isFinishing()) return;
        // chat lines: "RRGGBBAA\x1ftext" separated by newlines
        String chat = nativeChatLines();
        if (chat != null && !chat.equals(lastChat) && chatView != null) {
            lastChat = chat;
            StringBuilder html = new StringBuilder();
            for (String line : chat.split("\n")) {
                int sep = line.indexOf('\u001f');
                if (sep != 8) continue;
                if (html.length() > 0) html.append("<br>");
                html.append("<font color=\"#").append(line.substring(0, 6)).append("\">")
                    .append(esc(line.substring(9))).append("</font>");
            }
            chatView.setText(android.text.Html.fromHtml(html.toString()));
        }
        if (gameText != null && gameTextUntil != 0 && System.currentTimeMillis() > gameTextUntil) {
            gameText.setVisibility(View.GONE);
            gameTextUntil = 0;
        }
        if (dialogOpen) return;           // one server dialog at a time
        String ev = nativePollUi();
        if (ev == null) return;
        String[] f = ev.split("\u001f", -1);
        if (f[0].equals("T") && f.length >= 4) {
            gameText.setText(f[3]);
            gameText.setVisibility(View.VISIBLE);
            gameTextUntil = System.currentTimeMillis() + Math.max(500, Integer.parseInt(f[1]));
        } else if (f[0].equals("D") && f.length >= 7) {
            showServerDialog(Integer.parseInt(f[1]), Integer.parseInt(f[2]), f[3], f[4], f[5], f[6]);
        }
    }

    /** style: 0 message, 1 input, 2 list, 3 password (SA-MP numbering) */
    static void showServerDialog(final int id, final int style, String title, String text,
                                 String b1, String b2) {
        dialogOpen = true;
        final boolean[] answered = {false};
        AlertDialog.Builder b = new AlertDialog.Builder(act).setTitle(title).setCancelable(false);
        final EditText input = (style == 1 || style == 3) ? new EditText(act) : null;
        if (style == 2) {
            final String[] items = text.split("\n");
            b.setItems(items, new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int which) {
                    answered[0] = true;
                    nativeDialogResponse(id, 1, which, items[which]);
                }
            });
        } else if (input != null) {
            LinearLayout root = new LinearLayout(act);
            root.setOrientation(LinearLayout.VERTICAL);
            root.setPadding(40, 10, 40, 0);
            TextView msg = new TextView(act);
            msg.setText(text);
            root.addView(msg);
            input.setSingleLine();
            input.setInputType(style == 3
                ? InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD
                : InputType.TYPE_CLASS_TEXT);
            root.addView(input);
            b.setView(root);
        } else {
            b.setMessage(text);
        }
        if (style != 2 && b1.length() > 0) {
            b.setPositiveButton(b1, new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    answered[0] = true;
                    nativeDialogResponse(id, 1, -1, input != null ? input.getText().toString() : "");
                }
            });
        }
        if (b2.length() > 0 || style == 2) {
            b.setNegativeButton(b2.length() > 0 ? b2 : "Закрыть", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    answered[0] = true;
                    nativeDialogResponse(id, 0, -1, input != null ? input.getText().toString() : "");
                }
            });
        }
        b.setOnDismissListener(new DialogInterface.OnDismissListener() {
            public void onDismiss(DialogInterface d) {
                dialogOpen = false;
                if (!answered[0]) nativeDialogResponse(id, 0, -1, "");
            }
        });
        b.show();
    }

    static void showCrashDialog(String crash) {
        TextView tv = new TextView(act);
        tv.setText(crash);
        tv.setTextSize(11);
        tv.setPadding(30, 20, 30, 20);
        new AlertDialog.Builder(act)
            .setTitle("GTA3MP: прошлый запуск завершился вылетом. Этот запуск — без мультиплеера; "
                    + "если игра снова вылетит, значит падает сама игра (копия: Download/gta3mp_crash.txt)")
            .setView(tv)
            .setCancelable(false)
            .setPositiveButton("Безопасный режим", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    try { new FileOutputStream(safeModeFile()).close(); } catch (Throwable t) { }
                    toast("GTA3MP: безопасный режим включится после перезапуска игры");
                }
            })
            .setNegativeButton("Продолжить", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    try { afterCrashCheck(); } catch (Throwable t) { }
                }
            })
            .show();
    }

    static SharedPreferences prefs() {
        return act.getSharedPreferences(PREFS, 0);
    }

    static void toast(final String s) {
        act.runOnUiThread(new Runnable() {
            public void run() {
                try { Toast.makeText(act, s, Toast.LENGTH_LONG).show(); } catch (Throwable t) { }
            }
        });
    }

    static EditText field(LinearLayout root, String label, String value, int inputType) {
        TextView l = new TextView(act);
        l.setText(label);
        root.addView(l);
        EditText e = new EditText(act);
        e.setSingleLine();
        e.setInputType(inputType);
        e.setText(value);
        root.addView(e);
        return e;
    }

    static void showConnectDialog() {
        if (act == null || act.isFinishing()) return;
        SharedPreferences p = prefs();
        LinearLayout root = new LinearLayout(act);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(40, 20, 40, 0);
        final EditText nick = field(root, "Ник (3-23 символа, латиница, без пробелов)",
                p.getString("nick", ""), InputType.TYPE_CLASS_TEXT);
        final EditText host = field(root, "Сервер (IP или домен)",
                p.getString("host", ""), InputType.TYPE_CLASS_TEXT);
        final EditText port = field(root, "Порт",
                String.valueOf(p.getInt("port", 7777)), InputType.TYPE_CLASS_NUMBER);
        final EditText spawn = field(root, "Точка появления (Портленд): 1 — больница, 2 — полицейский участок",
                String.valueOf(p.getInt("spawn", 1)), InputType.TYPE_CLASS_NUMBER);
        final EditText scale = field(root, "Размер текста MP (1.0 = обычный)",
                String.valueOf(p.getFloat("text_scale", 1.0f)),
                InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL);
        TextView status = new TextView(act);
        status.setText("GTA3MP " + VERSION + " — статус: " + nativeStatus()
                + "\nОнлайн: без сюжета, появление в выбранной точке."
                + "\nОдиночная игра: обычный сюжет, мультиплеер не вмешивается."
                + "\nВ той же Wi-Fi, что и ПК с сервером, вводите его локальный IP (192.168.x.x).");
        root.addView(status);

        new AlertDialog.Builder(act)
            .setTitle("GTA3MP — мультиплеер")
            .setView(root)
            .setCancelable(false)
            .setPositiveButton("Играть онлайн", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    int prt = 7777;
                    float sc = 1.0f;
                    try { prt = Integer.parseInt(port.getText().toString().trim()); } catch (Exception e) { }
                    try { sc = Float.parseFloat(scale.getText().toString().trim()); } catch (Exception e) { }
                    String n = nick.getText().toString().trim();
                    String h = host.getText().toString().trim();
                    prefs().edit().putString("nick", n).putString("host", h)
                        .putInt("port", prt).putFloat("text_scale", sc).commit();
                    nativeSetTextScale(sc);
                    int sp = 1;
                    try { sp = Integer.parseInt(spawn.getText().toString().trim()); } catch (Exception e) { }
                    if (sp != 2) sp = 1;
                    prefs().edit().putInt("online", 1).putInt("spawn", sp).commit();
                    goOnline(h, prt, n, sp);
                }
            })
            .setNegativeButton("Одиночная игра", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    prefs().edit().putInt("online", 0).commit();
                    nativeSetFreeroam(0);
                    nativeDisconnect();
                }
            })
            .show();
    }

    /** Online mode = free roam (story scripts paused, spawn point) + connect. */
    static void goOnline(String host, int port, String nick, int spawn) {
        nativeSetFreeroam(spawn);
        connect(host, port, nick);
    }

    static void connect(final String host, final int port, final String nick) {
        new Thread(new Runnable() {
            public void run() {
                try { doConnect(host, port, nick); } catch (Throwable t) { toast("GTA3MP: " + t); }
            }
        }, "gta3mp-connect").start();
    }

    static void doConnect(final String host, final int port, final String nick) {
        String ip = null;
        try {
            for (InetAddress a : InetAddress.getAllByName(host)) {
                if (a instanceof Inet4Address) { ip = a.getHostAddress(); break; }
            }
        } catch (Exception e) { }
        if (ip == null) {
            toast("GTA3MP: не удалось найти сервер " + host);
            return;
        }
        int r = nativeConnect(ip, port, nick);
        if (r == -2) { toast("GTA3MP: неверный ник (3-23 символа, без пробелов)"); return; }
        if (r != 0) { toast("GTA3MP: ошибка подключения (" + r + ")"); return; }
        toast("GTA3MP: подключение к " + host + ":" + port + "...");
        try { Thread.sleep(4000); } catch (InterruptedException e) { }
        toast("GTA3MP: " + nativeStatus());
    }

    static void ensureChatButton() {
        if (act == null || act.isFinishing()) return;
        if (chatButton != null && chatButton.getParent() != null) return;
        chatButton = new Button(act);
        chatButton.setText("Чат");
        chatButton.setTextSize(12);
        chatButton.setBackgroundColor(0x80000000);
        chatButton.setTextColor(0xFFFFFFFF);
        chatButton.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { showChatDialog(); }
        });
        chatButton.setOnLongClickListener(new View.OnLongClickListener() {
            public boolean onLongClick(View v) { showConnectDialog(); return true; }
        });
        act.addContentView(chatButton, lp(Gravity.TOP | Gravity.CENTER_HORIZONTAL, -260, 0));
    }

    static void showChatDialog() {
        final EditText e = new EditText(act);
        e.setSingleLine();
        e.setInputType(InputType.TYPE_CLASS_TEXT);
        new AlertDialog.Builder(act)
            .setTitle("Сообщение в чат")
            .setView(e)
            .setPositiveButton("Отправить", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) {
                    String t = e.getText().toString().trim();
                    if (t.length() > 0 && nativeChat(t) != 0) toast("GTA3MP: нет подключения");
                }
            })
            .setNeutralButton("Настройки", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) { showConnectDialog(); }
            })
            .setNegativeButton("Отмена", null)
            .show();
    }
}
