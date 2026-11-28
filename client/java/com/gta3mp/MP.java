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
import java.net.Inet4Address;
import java.net.InetAddress;

/**
 * GTA3MP Java side: connection dialog, chat button and the JNI bridge to
 * libgta3mp.so. Called from the patched com.rockstar.gta3.GTA3:
 *   GTA3.<clinit>  -> System.loadLibrary("gta3mp") (right after "R1")
 *   GTA3.onCreate  -> MP.onCreate(this)            (before return)
 */
public final class MP {
    public static final String VERSION = "0.1.1";
    private static final String PREFS = "gta3mp";

    static native void nativeInit(String filesDir);
    static native int nativeConnect(String ip, int port, String nick);
    static native void nativeDisconnect();
    static native int nativeChat(String text);
    static native String nativeStatus();
    static native void nativeSetTextScale(float scale);

    static Activity act;
    static Handler ui;
    static Button chatButton;

    private MP() { }

    public static void onCreate(Activity a) {
        try {
            act = a;
            ui = new Handler(Looper.getMainLooper());
            File dir = a.getExternalFilesDir(null);
            if (dir == null) dir = a.getFilesDir();
            nativeInit(dir.getAbsolutePath());
            nativeSetTextScale(prefs().getFloat("text_scale", 1.0f));
            ui.postDelayed(new Runnable() {
                public void run() { showConnectDialog(); }
            }, 2500);
            ui.postDelayed(new Runnable() {
                public void run() { ensureChatButton(); ui.postDelayed(this, 5000); }
            }, 4000);
        } catch (Throwable t) {
            // never break the game because of the multiplayer layer
        }
    }

    static SharedPreferences prefs() {
        return act.getSharedPreferences(PREFS, 0);
    }

    static void toast(final String s) {
        act.runOnUiThread(new Runnable() {
            public void run() { Toast.makeText(act, s, Toast.LENGTH_LONG).show(); }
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
        final EditText scale = field(root, "Размер текста MP (1.0 = обычный)",
                String.valueOf(p.getFloat("text_scale", 1.0f)),
                InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL);
        TextView status = new TextView(act);
        status.setText("GTA3MP " + VERSION + " — статус: " + nativeStatus());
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
                    connect(h, prt, n);
                }
            })
            .setNegativeButton("Одиночная игра", new DialogInterface.OnClickListener() {
                public void onClick(DialogInterface d, int w) { nativeDisconnect(); }
            })
            .show();
    }

    static void connect(final String host, final int port, final String nick) {
        new Thread(new Runnable() {
            public void run() {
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
        }, "gta3mp-connect").start();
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
        act.addContentView(chatButton, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.CENTER_HORIZONTAL));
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
