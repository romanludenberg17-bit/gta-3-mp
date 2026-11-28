package com.gta3mp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.MotionEvent;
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
    public static final String VERSION = "0.5.9";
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
    static native int nativeMarkerPrompt();
    static native void nativeMarkerAction();
    static native void nativeSetAutostart(int on);
    static native void nativeSetCamera(int modern);
    static native int nativeLookActive();
    static native void nativeLook(float dx, float dy);
    static native void nativeSetCarFov(float fov);
    static native void nativeSetRemoteFire(int on);
    static native void nativeSetVehSync(int on);
    static native int nativePassengerPrompt();
    static native void nativeEnterPassenger();
    static native void nativeDealerShow(int index);
    static native void nativeDealerZoom(int dir);
    static native void nativeDealerClose();
    static native int nativeMyRole();
    static native int nativePauseMenu();
    static native void nativeResume();
    static native int nativeCrosshair();
    static native int nativeAimButton();
    static native void nativeSetAim(int on);
    static native int nativeGameButtonAt(float x, float y);
    static native void nativeSetButtonProbe(int on);
    static native int nativeNickCheck(String nick);
    static native int nativeConnState();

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
            fullscreen();
            try { DataMods.apply(a, a.getSharedPreferences(PREFS, 0).getInt("gta4_driving", 1) == 1); }
            catch (Throwable t) { }
            Ui.init(a);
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
            if (crash.indexOf("stage: remote_fire") >= 0 || crash.indexOf("stage: remote_weapon") >= 0) {
                prefs().edit().putInt("remote_fire", 0).commit();
                crash = "Отрисовка выстрелов других игроков отключена (вылет). Включить: «Чат» (долгое "
                    + "нажатие) → Управление.\n\n" + crash;
            }
            if (crash.indexOf("stage: veh") >= 0 || crash.indexOf("stage: warp") >= 0
                    || crash.indexOf("stage: mp_frame:veh") >= 0) {
                prefs().edit().putInt("veh_sync", 0).commit();
                crash = "Синхронизация машин отключена (вылет в её коде). Включить: «Чат» (долгое "
                    + "нажатие) → Управление.\n\n" + crash;
            }
            if (crash.indexOf("button_probe") >= 0 || crash.indexOf("GetButtonAt") >= 0
                    || crash.indexOf("GetHUDElementAt") >= 0) {
                prefs().edit().putInt("button_probe", 0).commit();
                crash = "Определение кнопок игры для обзора отключено (вылет), обзор работает "
                    + "свайпом.\n\n" + crash;
            }
            if (crash.indexOf("stage: autostart") >= 0) {
                prefs().edit().putInt("autostart", 0).commit();
                crash = "Автовход в онлайн отключён (вылет при старте новой игры). Включить снова: "
                    + "долгое нажатие на «Чат» → Управление.\n\n" + crash;
            }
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
        applyControls();
        final boolean auto = p.getInt("online", 0) == 1 && p.getString("host", Defaults.HOST).length() > 0;
        if (auto) {
            goOnline(p.getString("host", Defaults.HOST), p.getInt("port", Defaults.PORT), p.getString("nick", ""),
                    p.getInt("spawn", 1));
            toast("GTA3MP: онлайн, сервер " + p.getString("host", Defaults.HOST) + ":" + p.getInt("port", Defaults.PORT)
                    + (autostartOn() ? ". Вход в мир начнётся сам." : ". Начните новую игру.")
                    + " Настройки — долгое нажатие на «Чат».");
        }
        // First start: the connect panel appears over the main menu (before any story
        // intro); "Играть онлайн" then starts the game by itself. Long-press on "Чат"
        // opens it at any time.
        ui.postDelayed(new Runnable() {
            boolean asked = auto;
            public void run() {
                try {
                    ensureChatButton();
                    ensureOverlay();
                    if (!asked) {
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
        ui.postDelayed(new Runnable() {
            public void run() {
                // crosshair + aim button follow the game quickly (aiming on/off, weapon switch)
                try { if (act != null && !act.isFinishing()) crosshairTick(); } catch (Throwable t) { }
                ui.postDelayed(this, 60);
            }
        }, 2000);
    }

    // ---------------------------------------------------------------- overlay
    static Button chatPill;
    static boolean chatBarOpen;

    /** chat (right of the radar), game text (centre), Чат/Меню pills; re-added if lost */
    static void ensureOverlay() {
        if (chatView == null || chatView.getParent() == null) {
            chatView = Ui.shadowText(12.5f, 0xFFFFFFFF, false);
            chatView.setMaxLines(7);
            chatView.setLineSpacing(0f, 1.1f);
            chatView.setMaxWidth((int) (Ui.screenW * 0.30f));
            act.addContentView(chatView, Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.LEFT,
                (int) (Ui.screenW * 0.165f), Ui.dp(50)));     // below the Чат/Меню pills
            lastChat = "";
        }
        if (gameText == null || gameText.getParent() == null) {
            gameText = Ui.shadowText(26, Ui.ACCENT, true);
            gameText.setGravity(Gravity.CENTER);
            gameText.setVisibility(View.GONE);
            act.addContentView(gameText, Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER_HORIZONTAL | Gravity.TOP,
                0, (int) (Ui.screenH * 0.30f)));
        }
        if (menuButton == null || menuButton.getParent() == null) {
            menuButton = Ui.floating("☰  Меню", new View.OnClickListener() {
                public void onClick(View v) {
                    if (nativeChat("/menu") != 0) showConnectDialog();
                }
            });
            act.addContentView(menuButton, Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.CENTER_HORIZONTAL,
                Ui.dp(60), Ui.dp(6)));
        }
    }

    static Button actionButton, passengerButton, adminButton;

    /** "Действие": houses, shops, gangs open only on this button, never by themselves */
    static void updateActionButton() {
        if (actionButton == null || actionButton.getParent() == null) {
            actionButton = Ui.button("✋  Действие", true, new View.OnClickListener() {
                public void onClick(View v) { nativeMarkerAction(); }
            });
            actionButton.setVisibility(View.GONE);
            FrameLayout.LayoutParams lp = Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 0, 0);
            lp.bottomMargin = Ui.dp(58);
            act.addContentView(actionButton, lp);
        }
        boolean show = !dialogOpen && nativeGameRunning() != 0 && nativeMarkerPrompt() >= 0;
        actionButton.setVisibility(show ? View.VISIBLE : View.GONE);
        if (passengerButton == null || passengerButton.getParent() == null) {
            passengerButton = Ui.button("🚗  Сесть пассажиром", true, new View.OnClickListener() {
                public void onClick(View v) { nativeEnterPassenger(); }
            });
            passengerButton.setVisibility(View.GONE);
            FrameLayout.LayoutParams lp = Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 0, 0);
            lp.bottomMargin = Ui.dp(108);
            act.addContentView(passengerButton, lp);
        }
        boolean pass = !dialogOpen && nativeGameRunning() != 0 && nativePassengerPrompt() >= 0;
        passengerButton.setVisibility(pass ? View.VISIBLE : View.GONE);
        // the server owner only: a small 🛡 pill next to Чат/Меню opens the admin panel
        if (adminButton == null || adminButton.getParent() == null) {
            adminButton = Ui.floating("🛡", new View.OnClickListener() {
                public void onClick(View v) { nativeChat("/admin"); }
            });
            adminButton.setMinimumWidth(Ui.dp(44));
            adminButton.setVisibility(View.GONE);
            act.addContentView(adminButton, Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.CENTER_HORIZONTAL,
                -Ui.dp(152), Ui.dp(6)));           // left of "Чат": the game's camera button is right
        }
        adminButton.setVisibility(nativeMyRole() == 2 ? View.VISIBLE : View.GONE);   // the owner only
    }

    static String esc(String s) {
        return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;");
    }

    // ------------------------------------------------------------ PC-style pause menu
    static final String TELEGRAM = "https://t.me/rommy_apps";
    static FrameLayout pauseMenu;
    static boolean pauseSkipped;          // "Карта и настройки игры": the game's own menu this time

    static void pauseTick() {
        boolean open = nativePauseMenu() != 0;
        if (!open) {
            pauseSkipped = false;
            if (pauseMenu != null) { Ui.remove(pauseMenu); pauseMenu = null; }
            return;
        }
        if (pauseSkipped || (pauseMenu != null && pauseMenu.getParent() != null)) return;
        pauseMenu = buildPauseMenu();
        act.addContentView(pauseMenu, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));
    }

    static TextView pauseItem(String label, boolean primary, final Runnable r) {
        final TextView t = Ui.text(label, 19, primary ? 0xFF111111 : Ui.TEXT, true);
        t.setBackground(Ui.round(primary ? Ui.ACCENT : 0x26FFFFFF, 10, primary ? 0 : 0x40FFFFFF));
        t.setPadding(Ui.dp(18), Ui.dp(11), Ui.dp(18), Ui.dp(11));
        t.setClickable(true);
        t.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                try { r.run(); } catch (Throwable e) { }
            }
        });
        return t;
    }

    /** GTA III PC look: our picture, a solid dark column with the menu on the left */
    static FrameLayout buildPauseMenu() {
        FrameLayout root = new FrameLayout(act);
        root.setBackgroundColor(0xFF0B0F18);
        root.setClickable(true);                        // the game's menu underneath gets nothing
        try {
            android.widget.ImageView bg = new android.widget.ImageView(act);
            bg.setImageBitmap(android.graphics.BitmapFactory.decodeStream(act.getAssets().open("gta3mp/menu_bg.jpg")));
            bg.setScaleType(android.widget.ImageView.ScaleType.CENTER_CROP);
            root.addView(bg, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        } catch (Throwable t) { }
        LinearLayout list = new LinearLayout(act);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setGravity(Gravity.CENTER_VERTICAL);
        list.setBackgroundColor(0xF20E121C);
        list.setPadding(Ui.dp(28), Ui.dp(16), Ui.dp(28), Ui.dp(16));
        TextView head = Ui.text("ПАУЗА", 30, Ui.ACCENT, true);
        list.addView(head);
        View bar = new View(act);
        bar.setBackground(Ui.round(Ui.ACCENT, 2, 0));
        list.addView(bar, Ui.lin(Ui.dp(56), Ui.dp(3), Ui.dp(2)));
        int gap = Ui.dp(9);
        list.addView(pauseItem("Продолжить игру", true, new Runnable() {
            public void run() { nativeResume(); }
        }), Ui.lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Ui.dp(14)));
        list.addView(pauseItem("Настройки", false, new Runnable() {
            public void run() { showControlsDialog(); }
        }), Ui.lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, gap));
        list.addView(pauseItem("Сервер и ник", false, new Runnable() {
            public void run() { showConnectDialog(); }
        }), Ui.lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, gap));
        list.addView(pauseItem("Карта и меню игры", false, new Runnable() {
            public void run() { pauseSkipped = true; Ui.remove(pauseMenu); pauseMenu = null; }
        }), Ui.lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, gap));
        list.addView(pauseItem("Telegram канал", false, new Runnable() {
            public void run() {
                act.startActivity(new android.content.Intent(android.content.Intent.ACTION_VIEW,
                    android.net.Uri.parse(TELEGRAM)));
            }
        }), Ui.lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, gap));
        list.addView(pauseItem("Выйти из игры", false, new Runnable() {
            public void run() { nativeDisconnect(); System.exit(0); }
        }), Ui.lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, gap));
        TextView ver = Ui.text("GTA3MP " + VERSION + "   t.me/rommy_apps", 12, Ui.TEXT_DIM, false);
        list.addView(ver, Ui.lin(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Ui.dp(12)));
        root.addView(list, new FrameLayout.LayoutParams((int) (Ui.screenW * 0.36f),
            ViewGroup.LayoutParams.MATCH_PARENT, Gravity.LEFT));
        return root;
    }

    static void uiTick() {
        if (act == null || act.isFinishing()) return;
        try { pauseTick(); } catch (Throwable t) { }
        // chat lines: "RRGGBBAA\x1ftext" separated by newlines
        String chat = nativeChatLines();
        if (chat != null && !chat.equals(lastChat) && chatView != null) {
            lastChat = chat;
            int vi = chat.indexOf("(сервер ");
            if (vi >= 0 && !versionWarned) {
                int ve = chat.indexOf(')', vi);
                String sv = ve > vi ? chat.substring(vi + 8, ve) : "";
                versionWarned = true;
                // the same 0.x line is compatible (client-only fixes do not need a new server)
                if (!sv.equals("dev") && !minor(sv).equals(minor(VERSION)))
                    toast("GTA3MP: сервер версии " + sv + ", а игра " + VERSION
                        + ". Обновите сервер (новый архив Server-Windows), иначе часть функций не работает.");
            }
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
        updateActionButton();
        ensureLookZone();
        if (dialogOpen) return;           // one server dialog at a time
        // server dialogs wait until the player is in the world (not over the menu,
        // the loading screen or the intro)
        if (nativeGameRunning() == 0) return;
        String ev = nativePollUi();
        if (ev == null) return;
        String[] f = ev.split("\u001f", -1);
        if (f[0].equals("T") && f.length >= 4) {
            boolean big = !"1".equals(f[2]);
            gameText.setTextSize(big ? 26 : 18);
            gameText.setTextColor(big ? Ui.ACCENT : 0xFFFFFFFF);
            gameText.setText(f[3]);
            gameText.setVisibility(View.VISIBLE);
            gameTextUntil = System.currentTimeMillis() + Math.max(500, Integer.parseInt(f[1]));
        } else if (f[0].equals("C") && f.length >= 4) {
            String[] names = new String[(f.length - 2) / 2];
            int[] prices = new int[names.length];
            for (int i = 0; i < names.length; i++) {
                names[i] = f[2 + i * 2];
                try { prices[i] = Integer.parseInt(f[3 + i * 2]); } catch (Exception e) { }
            }
            showDealer(Integer.parseInt(f[1]), names, prices);
        } else if (f[0].equals("D") && f.length >= 7) {
            showServerDialog(Integer.parseInt(f[1]), Integer.parseInt(f[2]), f[3], f[4], f[5], f[6]);
        }
    }

    // ------------------------------------------------------------ showroom
    static FrameLayout dealerBar;
    static int dealerIdx;

    static String money(int v) {
        String s = String.valueOf(v), out = "";
        while (s.length() > 3) { out = " " + s.substring(s.length() - 3) + out; s = s.substring(0, s.length() - 3); }
        return "$" + s + out;
    }

    /** the 3D showroom: the car turns in front of the camera, arrows switch models */
    static void showDealer(final int dialog, final String[] names, final int[] prices) {
        if (dealerBar != null) Ui.remove(dealerBar);
        dialogOpen = true;
        dealerIdx = 0;
        dealerBar = new FrameLayout(act);
        LinearLayout card = new LinearLayout(act);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        card.setBackground(Ui.round(Ui.PANEL, 16, 0x33F2B705));
        card.setPadding(Ui.dp(16), Ui.dp(10), Ui.dp(16), Ui.dp(10));
        final TextView title = Ui.text("", 20, Ui.TEXT, true);
        title.setGravity(Gravity.CENTER);
        final TextView price = Ui.text("", 16, Ui.ACCENT, true);
        price.setGravity(Gravity.CENTER);
        final Runnable refresh = new Runnable() {
            public void run() {
                title.setText("◀   " + names[dealerIdx] + "   ▶");
                price.setText(money(prices[dealerIdx]) + "   ·   " + (dealerIdx + 1) + " / " + names.length);
                nativeDealerShow(dealerIdx);
            }
        };
        card.addView(title);
        card.addView(price);
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        bp.leftMargin = Ui.dp(5);
        bp.rightMargin = Ui.dp(5);
        row.addView(Ui.button("◀", false, new View.OnClickListener() {
            public void onClick(View v) { dealerIdx = (dealerIdx + names.length - 1) % names.length; refresh.run(); }
        }), bp);
        row.addView(Ui.button("🔍 −", false, new View.OnClickListener() {
            public void onClick(View v) { nativeDealerZoom(-1); }
        }), bp);
        row.addView(Ui.button("🔍 +", false, new View.OnClickListener() {
            public void onClick(View v) { nativeDealerZoom(1); }
        }), bp);
        row.addView(Ui.button("▶", false, new View.OnClickListener() {
            public void onClick(View v) { dealerIdx = (dealerIdx + 1) % names.length; refresh.run(); }
        }), bp);
        row.addView(Ui.button("Купить", true, new View.OnClickListener() {
            public void onClick(View v) {
                closeDealer();
                nativeDialogResponse(dialog, 1, dealerIdx, "");
            }
        }), bp);
        row.addView(Ui.button("✕", false, new View.OnClickListener() {
            public void onClick(View v) {
                closeDealer();
                nativeDialogResponse(dialog, 0, -1, "");
            }
        }), bp);
        card.addView(row, Ui.lin(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Ui.dp(8)));
        FrameLayout.LayoutParams lp = Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 0, 0);
        lp.bottomMargin = Ui.dp(14);
        dealerBar.addView(card, lp);
        act.addContentView(dealerBar, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));
        refresh.run();
    }

    static void closeDealer() {
        nativeDealerClose();
        if (dealerBar != null) Ui.remove(dealerBar);
        dealerBar = null;
        dialogOpen = false;
    }

    /** style: 0 message, 1 input, 2 list ("left\tright" rows), 3 password (SA-MP numbering) */
    static long autoLoginAt;

    static String minor(String v) {
        int a = v.indexOf('.'), b = a < 0 ? -1 : v.indexOf('.', a + 1);
        return b < 0 ? v : v.substring(0, b);
    }
    static Button rememberBox;

    static String pwKey() {
        SharedPreferences p = prefs();
        return "pw_" + p.getString("host", Defaults.HOST) + "_" + p.getString("nick", "");
    }

    static void showServerDialog(final int id, final int style, String title, String text,
                                 String b1, String b2) {
        // password dialog with a remembered password: answer it once by ourselves
        if (style == 3) {
            String saved = prefs().getString(pwKey(), "");
            long now = System.currentTimeMillis();
            boolean refused = autoLoginAt != 0 && now - autoLoginAt < 8000;  // asked again at once
            autoLoginAt = 0;
            if (refused) {
                prefs().edit().remove(pwKey()).commit();
            } else if (saved.length() > 0) {
                autoLoginAt = now;
                nativeDialogResponse(id, 1, -1, saved);
                return;
            }
        }
        dialogOpen = true;
        final Ui.Panel panel = new Ui.Panel(title);
        final boolean[] done = {false};
        final EditText[] input = {null};
        if (style == 2) {
            final String[] items = text.split("\n");
            for (int i = 0; i < items.length; i++) {
                final int which = i;
                panel.row(items[i], new View.OnClickListener() {
                    public void onClick(View v) {
                        if (done[0]) return;
                        done[0] = true;
                        panel.close();
                        dialogOpen = false;
                        nativeDialogResponse(id, 1, which, items[which]);
                    }
                });
            }
        } else {
            if (text.length() > 0) panel.message(text);
            if (style == 1 || style == 3)
                input[0] = panel.field(null, "", style == 3 ? "Пароль" : "",
                    style == 3 ? Ui.PASSWORD_INPUT : Ui.TEXT_INPUT);
            if (style == 3) {
                final Button remember = Ui.button("☑  Запомнить пароль", false, null);
                remember.setTag(Boolean.TRUE);
                remember.setOnClickListener(new View.OnClickListener() {
                    public void onClick(View v) {
                        boolean on = !Boolean.TRUE.equals(remember.getTag());
                        remember.setTag(on);
                        remember.setText((on ? "☑" : "☐") + "  Запомнить пароль");
                    }
                });
                panel.body.addView(remember, Ui.lin(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT, Ui.dp(8)));
                rememberBox = remember;
            }
        }
        View.OnClickListener answer1 = new View.OnClickListener() {
            public void onClick(View v) {
                if (done[0]) return;
                done[0] = true;
                panel.close();
                dialogOpen = false;
                String txt = input[0] != null ? input[0].getText().toString() : "";
                if (style == 3 && rememberBox != null && Boolean.TRUE.equals(rememberBox.getTag())
                        && txt.length() > 0) {
                    prefs().edit().putString(pwKey(), txt).commit();
                }
                nativeDialogResponse(id, 1, -1, txt);
            }
        };
        View.OnClickListener answer0 = new View.OnClickListener() {
            public void onClick(View v) {
                if (done[0]) return;
                done[0] = true;
                panel.close();
                dialogOpen = false;
                nativeDialogResponse(id, 0, -1, input[0] != null ? input[0].getText().toString() : "");
            }
        };
        panel.button(b2.length() > 0 ? b2 : (style == 2 ? "Закрыть" : ""), false, answer0);
        if (style != 2) panel.button(b1.length() > 0 ? b1 : "OK", true, answer1);
        panel.show();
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

    static void showConnectDialog() {
        if (act == null || act.isFinishing()) return;
        SharedPreferences p = prefs();
        final Ui.Panel panel = new Ui.Panel("GTA3MP — мультиплеер");
        panel.message("Статус: " + nativeStatus() + "\nВ той же Wi-Fi, что и ПК с сервером, укажите его локальный IP (192.168.x.x).");
        final EditText nick = panel.field("НИК", p.getString("nick", ""), "латиница, 3–23 символа", Ui.TEXT_INPUT);
        final EditText host = panel.field("СЕРВЕР", p.getString("host", Defaults.HOST), "IP или домен", Ui.TEXT_INPUT);
        final EditText port = panel.field("ПОРТ", String.valueOf(p.getInt("port", Defaults.PORT)), "7777", Ui.NUMBER_INPUT);
        final EditText spawn = panel.field("ПОЯВЛЕНИЕ: 1 — БОЛЬНИЦА, 2 — ПОЛИЦИЯ",
            String.valueOf(p.getInt("spawn", 1)), "1", Ui.NUMBER_INPUT);
        panel.button("Управление", false, new View.OnClickListener() {
            public void onClick(View v) { panel.close(); showControlsDialog(); }
        });
        panel.button("Одиночная игра", false, new View.OnClickListener() {
            public void onClick(View v) {
                panel.close();
                prefs().edit().putInt("online", 0).commit();
                nativeSetAutostart(0);
                nativeSetFreeroam(0);
                nativeDisconnect();
            }
        });
        panel.button("Играть онлайн", true, new View.OnClickListener() {
            public void onClick(View v) {
                int prt = 7777, sp = 1;
                try { prt = Integer.parseInt(port.getText().toString().trim()); } catch (Exception e) { }
                try { sp = Integer.parseInt(spawn.getText().toString().trim()); } catch (Exception e) { }
                if (sp != 2) sp = 1;
                String n = nick.getText().toString().trim();
                String h = host.getText().toString().trim();
                if (h.length() == 0) { toast("Укажите сервер"); return; }
                String bad = nickProblem(n);
                if (bad != null) { toast(bad); return; }
                panel.close();
                prefs().edit().putString("nick", n).putString("host", h).putInt("port", prt)
                    .putInt("online", 1).putInt("spawn", sp).commit();
                goOnline(h, prt, n, sp);
            }
        });
        panel.show();
    }

    /** Online mode = free roam (story scripts paused, spawn point) + connect. */
    static void goOnline(String host, int port, String nick, int spawn) {
        nativeSetFreeroam(spawn);
        connect(host, port, nick);
        // straight into the world: the main menu's "New game" is pressed for the player
        if (autostartOn()) nativeSetAutostart(1);
    }

    static boolean autostartOn() { return prefs().getInt("autostart", 1) == 1; }

    static void applyControls() {
        SharedPreferences p = prefs();
        nativeSetCamera(p.getInt("cam_modern", 1));
        nativeSetCarFov(p.getFloat("car_fov", 80f));
        nativeSetRemoteFire(p.getInt("remote_fire", 1));
        nativeSetVehSync(p.getInt("veh_sync", 1));
        nativeSetButtonProbe(p.getInt("button_probe", 1));
    }

    /** the game under the camera cut-out too (no black bar), no system bars */
    static void fullscreen() {
        try {
            android.view.Window w = act.getWindow();
            android.view.WindowManager.LayoutParams lp = w.getAttributes();
            lp.layoutInDisplayCutoutMode = android.os.Build.VERSION.SDK_INT >= 30 ? 3 : 1;
            w.setAttributes(lp);
        } catch (Throwable t) { }
        try {
            act.getWindow().getDecorView().setSystemUiVisibility(0x1706);   // immersive sticky
        } catch (Throwable t) { }
    }

    static final float[] FOVS = {70f, 80f, 90f, 100f};

    // ------------------------------------------------------------ controls
    static final float[] SENS = {0.5f, 0.75f, 1f, 1.5f, 2f, 3f};

    static void showControlsDialog() {
        final SharedPreferences p = prefs();
        final Ui.Panel panel = new Ui.Panel("Управление");
        final boolean modern = p.getInt("cam_modern", 1) == 1;
        final float sens = p.getFloat("cam_sens", 1f);
        final boolean inv = p.getInt("cam_invert", 0) == 1;
        final boolean autos = autostartOn();
        panel.message("Современная камера: проведите пальцем по правой половине экрана, чтобы осмотреться; "
            + "персонаж бежит туда, куда смотрит камера, и стреляет по прицелу без автонаводки.");
        panel.row("📷  Камера\t" + (modern ? "современная" : "классическая"), new View.OnClickListener() {
            public void onClick(View v) {
                p.edit().putInt("cam_modern", modern ? 0 : 1).commit();
                applyControls();
                panel.close();
                showControlsDialog();
            }
        });
        panel.row("🎚  Чувствительность\t" + sens + "x", new View.OnClickListener() {
            public void onClick(View v) {
                int i = 0;
                while (i < SENS.length && SENS[i] <= sens + 0.01f) i++;
                p.edit().putFloat("cam_sens", SENS[i % SENS.length]).commit();
                panel.close();
                showControlsDialog();
            }
        });
        final boolean invx = p.getInt("cam_invert_x", 0) == 1;
        panel.row("↔  Инверсия по горизонтали\t" + (invx ? "вкл" : "выкл"), new View.OnClickListener() {
            public void onClick(View v) {
                p.edit().putInt("cam_invert_x", invx ? 0 : 1).commit();
                panel.close();
                showControlsDialog();
            }
        });
        panel.row("↕  Инверсия по вертикали\t" + (inv ? "вкл" : "выкл"), new View.OnClickListener() {
            public void onClick(View v) {
                p.edit().putInt("cam_invert", inv ? 0 : 1).commit();
                panel.close();
                showControlsDialog();
            }
        });
        final float fov = p.getFloat("car_fov", 80f);
        panel.row("🚗  Обзор в машине (FOV)\t" + (int) fov + "°", new View.OnClickListener() {
            public void onClick(View v) {
                int i = 0;
                while (i < FOVS.length && FOVS[i] <= fov + 0.5f) i++;
                p.edit().putFloat("car_fov", FOVS[i % FOVS.length]).commit();
                applyControls();
                panel.close();
                showControlsDialog();
            }
        });
        final boolean gta4 = p.getInt("gta4_driving", 1) == 1;
        panel.row("🏁  Вождение как в GTA 4\t" + (gta4 ? "вкл" : "выкл"), new View.OnClickListener() {
            public void onClick(View v) {
                p.edit().putInt("gta4_driving", gta4 ? 0 : 1).commit();
                toast("Вождение применится после перезапуска игры");
                panel.close();
                showControlsDialog();
            }
        });
        final boolean fire = p.getInt("remote_fire", 1) == 1;
        panel.row("🔫  Выстрелы других игроков\t" + (fire ? "видны" : "скрыты"), new View.OnClickListener() {
            public void onClick(View v) {
                p.edit().putInt("remote_fire", fire ? 0 : 1).commit();
                applyControls();
                panel.close();
                showControlsDialog();
            }
        });
        final boolean vs = p.getInt("veh_sync", 1) == 1;
        panel.row("🚙  Машины других игроков\t" + (vs ? "вкл" : "выкл"), new View.OnClickListener() {
            public void onClick(View v) {
                p.edit().putInt("veh_sync", vs ? 0 : 1).commit();
                applyControls();
                panel.close();
                showControlsDialog();
            }
        });
        panel.row("🚀  Сразу в онлайн при запуске\t" + (autos ? "вкл" : "выкл"), new View.OnClickListener() {
            public void onClick(View v) {
                p.edit().putInt("autostart", autos ? 0 : 1).commit();
                panel.close();
                showControlsDialog();
            }
        });
        panel.button("Готово", true, new View.OnClickListener() {
            public void onClick(View v) { panel.close(); }
        });
        panel.show();
    }

    static boolean touchRouterInstalled;
    static boolean versionWarned;

    /** camera look by swipe (TouchRouter cuts the look finger out of the game's touches) */
    static void ensureLookZone() {
        if (touchRouterInstalled) return;
        touchRouterInstalled = true;
        TouchRouter.install(act);
    }

    /** may a finger in the look area turn the camera now? */
    static boolean lookAllowed() {
        return !dialogOpen && pauseMenu == null && dealerBar == null && nativeLookActive() != 0;
    }

    // ---------------------------------------------------------- crosshair + aim button
    static View dot, ring, ringOut;
    static View aimButton;
    static int aimL, aimT, aimR, aimB;          // its rectangle on the screen (TouchRouter)
    static volatile boolean aimVisible;

    static boolean aimHit(float x, float y) {
        return aimVisible && x >= aimL && x <= aimR && y >= aimT && y <= aimB;
    }

    static void setAim(boolean on) {
        nativeSetAim(on ? 1 : 0);
        final boolean o = on;
        if (aimButton != null) ui.post(new Runnable() {
            public void run() { aimButton.setAlpha(o ? 1f : 0.6f); }
        });
    }

    static android.graphics.drawable.GradientDrawable oval(int fill, int strokeW, int stroke) {
        android.graphics.drawable.GradientDrawable g = new android.graphics.drawable.GradientDrawable();
        g.setShape(android.graphics.drawable.GradientDrawable.OVAL);
        g.setColor(fill);
        if (strokeW > 0) g.setStroke(strokeW, stroke);
        return g;
    }

    static void place(View v, int cx, int cy, int size) {
        v.setLayoutParams(Ui.at(size, size, Gravity.TOP | Gravity.LEFT, cx - size / 2, cy - size / 2));
    }

    /** GTA SA crosshair while aiming: a white dot with a black edge, a ring for the shotgun */
    static void crosshairTick() {
        if (dot == null || dot.getParent() == null) {
            dot = new View(act);
            dot.setBackground(oval(0xFFFFFFFF, Math.max(1, Ui.dp(1.5f)), 0xFF000000));
            ringOut = new View(act);
            ringOut.setBackground(oval(0x00000000, Ui.dp(4), 0xB3000000));
            ring = new View(act);
            ring.setBackground(oval(0x00000000, Ui.dp(2), 0xFFFFFFFF));
            for (View v : new View[] {ringOut, ring, dot}) {
                v.setVisibility(View.GONE);
                act.addContentView(v, Ui.at(1, 1, Gravity.TOP | Gravity.LEFT, 0, 0));
            }
        }
        int pos = dialogOpen || pauseMenu != null ? -1 : nativeCrosshair();
        boolean shotgun = pos >= 0 && (pos & (1 << 29)) != 0;
        dot.setVisibility(pos >= 0 ? View.VISIBLE : View.GONE);
        ring.setVisibility(shotgun ? View.VISIBLE : View.GONE);
        ringOut.setVisibility(shotgun ? View.VISIBLE : View.GONE);
        if (pos >= 0) {
            int cx = (int) (((pos >> 15) & 0x3FFF) / 10000f * Ui.screenW);
            int cy = (int) ((pos & 0x7FFF) / 10000f * Ui.screenH);
            place(dot, cx, cy, Ui.dp(shotgun ? 5 : 7));
            place(ring, cx, cy, Ui.dp(46));
            place(ringOut, cx, cy, Ui.dp(48));
        }
        // the aim button with the game's own icon (assets/es2/lockon.png)
        if (aimButton == null || aimButton.getParent() == null) {
            View b;
            try {
                android.widget.ImageView iv = new android.widget.ImageView(act);
                iv.setImageBitmap(android.graphics.BitmapFactory.decodeStream(act.getAssets().open("es2/lockon.png")));
                b = iv;
            } catch (Throwable t) {
                b = Ui.floating("🎯", null);
            }
            aimButton = b;
            aimButton.setAlpha(0.6f);
            int size = Ui.dp(70);
            aimL = (int) (Ui.screenW * 0.80f);
            aimT = (int) (Ui.screenH * 0.24f);
            aimR = aimL + size;
            aimB = aimT + size;
            act.addContentView(aimButton, Ui.at(size, size, Gravity.TOP | Gravity.LEFT, aimL, aimT));
        }
        boolean show = !dialogOpen && pauseMenu == null && nativeAimButton() != 0;
        aimVisible = show;
        aimButton.setVisibility(show ? View.VISIBLE : View.GONE);
        if (!show) nativeSetAim(0);
    }

    static void lookDelta(float pxX, float pxY) {
        float dx = pxX / Ui.density, dy = pxY / Ui.density;
        SharedPreferences p = prefs();
        float k = p.getFloat("cam_sens", 1f);
        float sx = p.getInt("cam_invert_x", 0) == 1 ? -1f : 1f;
        // on foot the vertical axis felt inverted in 0.5.2: finger up = look up now
        float sy = p.getInt("cam_invert", 0) == 1 ? 1f : -1f;
        // mouse units: ~180 degrees per 300 dp horizontally, ~90 degrees vertically
        nativeLook(dx * 1.7f * k * sx, dy * 0.5f * k * sy);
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
        String bad = nickProblem(nick);
        if (bad != null) { toast(bad); reopenConnect(); return; }
        int r = nativeConnect(ip, port, nick);
        if (r == -2) { toast(nickProblem("")); reopenConnect(); return; }
        if (r != 0) { toast("GTA3MP: ошибка подключения (" + r + ")"); return; }
        toast("GTA3MP: подключение к " + host + ":" + port + "...");
        // watch the outcome for a while and explain refusals in plain words
        long until = System.currentTimeMillis() + 12000;
        boolean inUseShown = false;
        while (System.currentTimeMillis() < until) {
            try { Thread.sleep(300); } catch (InterruptedException e) { return; }
            int st = nativeConnState(), status = st / 100, reason = st % 100;
            if (status == 2) { toast("GTA3MP: подключено"); return; }            // MPN_CONNECTED
            if (status == 3) {                                                  // MPN_DENIED
                String why;
                switch (reason) {
                    case 1: why = "Версия игры и сервера не совпадает — обновите APK/сервер"; break;
                    case 2: why = "Сервер заполнен, попробуйте позже"; break;
                    case 3: why = "Некорректный никнейм: только латиница, цифры и _ . -, от 3 до 23 символов"; break;
                    case 5: why = "Недопустимый никнейм: ругательства и запрещённые слова нельзя"; break;
                    default: why = "Сервер отклонил подключение"; break;
                }
                toast("GTA3MP: " + why);
                reopenConnect();
                return;
            }
            if (reason == 4 && !inUseShown) {                                   // DENY_NICK_IN_USE
                inUseShown = true;
                toast("GTA3MP: этот никнейм уже используется на сервере. Если это вы — подождите "
                    + "несколько секунд, иначе смените ник (долгое нажатие на «Чат»)");
            }
        }
        toast("GTA3MP: " + nativeStatus());
    }

    /** null if the nick is fine, else what is wrong (Russian) */
    static String nickProblem(String n) {
        int r;
        try { r = nativeNickCheck(n == null ? "" : n); } catch (Throwable t) { return null; }
        if (r == 1) return "Некорректный никнейм: только латиница, цифры и _ . -, от 3 до 23 символов, без пробелов";
        if (r == 2) return "Недопустимый никнейм: ругательства и запрещённые слова нельзя";
        return null;
    }

    static void reopenConnect() {
        ui.postDelayed(new Runnable() {
            public void run() { try { showConnectDialog(); } catch (Throwable t) { } }
        }, 1500);
    }

    static void ensureChatButton() {
        if (act == null || act.isFinishing()) return;
        if (chatPill != null && chatPill.getParent() != null) return;
        chatPill = Ui.floating("💬  Чат", new View.OnClickListener() {
            public void onClick(View v) { showChatBar(); }
        });
        chatPill.setOnLongClickListener(new View.OnLongClickListener() {
            public boolean onLongClick(View v) { showConnectDialog(); return true; }
        });
        act.addContentView(chatPill, Ui.at(ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.CENTER_HORIZONTAL,
            -Ui.dp(60), Ui.dp(6)));
    }

    /** chat input bar at the top of the screen (keyboard opens, game stays visible) */
    static void showChatBar() {
        if (chatBarOpen) return;
        chatBarOpen = true;
        final FrameLayout backdrop = new FrameLayout(act);
        backdrop.setBackgroundColor(0x40000000);
        backdrop.setClickable(true);
        LinearLayout bar = new LinearLayout(act);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackground(Ui.round(Ui.PANEL, 14, 0x33F2B705));
        bar.setPadding(Ui.dp(10), Ui.dp(8), Ui.dp(10), Ui.dp(8));
        final EditText e = Ui.input("", "Сообщение или /команда", Ui.TEXT_INPUT);
        bar.addView(e, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final Runnable close = new Runnable() {
            public void run() {
                Ui.keyboard(e, false);
                Ui.remove(backdrop);
                chatBarOpen = false;
            }
        };
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        bp.leftMargin = Ui.dp(8);
        bar.addView(Ui.button("Отправить", true, new View.OnClickListener() {
            public void onClick(View v) {
                String t = e.getText().toString().trim();
                if (t.length() > 0 && nativeChat(t) != 0) toast("GTA3MP: нет подключения");
                close.run();
            }
        }), bp);
        bar.addView(Ui.button("✕", false, new View.OnClickListener() {
            public void onClick(View v) { close.run(); }
        }), bp);
        backdrop.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { close.run(); }
        });
        int w = Math.min(Ui.dp(640), (int) (Ui.screenW * 0.8f));
        backdrop.addView(bar, Ui.at(w, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.CENTER_HORIZONTAL, 0, Ui.dp(48)));
        act.addContentView(backdrop, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT));
        e.postDelayed(new Runnable() { public void run() { Ui.keyboard(e, true); } }, 120);
    }
}
