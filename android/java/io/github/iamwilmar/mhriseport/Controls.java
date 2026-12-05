package io.github.iamwilmar.mhriseport;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.Set;
import java.util.UUID;
import java.util.regex.Pattern;

// Los ajustes de los controles, guardados en las preferencias de la app ("controles"): los táctiles (si se ven, su
// opacidad y tamaño, la vibración, deslizar de un botón a otro, la zona muerta de sus sticks), dónde está cada control,
// los combos (un botón en pantalla, o uno del mando, que pulsa varios de la consola) y el mando físico (zona muerta,
// gatillos, dónde lee el stick derecho). TouchPad dibuja y lee los táctiles; lo del mando lo aplica el loader
// (GameActivity.nativePad).
final class Controls {
    // Bits de nn::hid::NpadButton, como en runtime/src/loader/android_main.cpp.
    static final long A = 1L, B = 1L << 1, X = 1L << 2, Y = 1L << 3, LSTICK = 1L << 4, RSTICK = 1L << 5, L = 1L << 6,
            R = 1L << 7, ZL = 1L << 8, ZR = 1L << 9, PLUS = 1L << 10, MINUS = 1L << 11, LEFT = 1L << 12, UP = 1L << 13,
            RIGHT = 1L << 14, DOWN = 1L << 15;
    // The sticks' directions (NpadButton has them too): in a combo or a mapped key one pushes its stick all the way
    // that way (the loader's force_sticks), over the finger's and the controller's
    static final long LS_LEFT = 1L << 16, LS_UP = 1L << 17, LS_RIGHT = 1L << 18, LS_DOWN = 1L << 19, RS_LEFT = 1L << 20,
            RS_UP = 1L << 21, RS_RIGHT = 1L << 22, RS_DOWN = 1L << 23;

    // Los botones que se pueden poner en un combo, en el orden del menú, y su nombre.
    static final long[] BUTTONS = {A, B, X, Y, L, R, ZL, ZR, PLUS, MINUS, LSTICK, RSTICK, UP, DOWN, LEFT, RIGHT,
            LS_UP, LS_DOWN, LS_LEFT, LS_RIGHT, RS_UP, RS_DOWN, RS_LEFT, RS_RIGHT};
    static final String[] NAMES = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "+", "−", "L3", "R3", "↑", "↓", "←", "→",
            "LS↑", "LS↓", "LS←", "LS→", "RS↑", "RS↓", "RS←", "RS→"};

    static String names(long mask) {
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < BUTTONS.length; i++) {
            if ((mask & BUTTONS[i]) == 0) continue;
            if (s.length() > 0) s.append('+');
            s.append(NAMES[i]);
        }
        return s.toString();
    }

    // Los controles en pantalla. Cada uno: dónde está su centro (fracción del ancho y del alto de la pantalla), su tamaño
    // (1: el suyo) y si se ve.
    enum Ctl {
        LSTICK, RSTICK, DPAD, A, B, X, Y, L, R, ZL, ZR, MINUS, PLUS, L3, R3, MENU, MOD, COMBO
    }

    static final class ComboGroup {
        String name;
        boolean enabled;

        ComboGroup(String name, boolean enabled) {
            this.name = name;
            this.enabled = enabled;
        }
    }

    static final class Control {
        final Ctl kind;
        final String id;
        final float[] home, place;
        boolean shown, hold, image, fit;
        int shape, icon, alpha, color, outline;
        String label;
        long combo, comboPad;
        int comboKey;
        ComboGroup group;

        Control(Ctl kind, String id, float[] home) {
            this.kind = kind;
            this.id = id;
            this.home = home;
            place = new float[3];
            resetLayout();
        }

        boolean combo() { return kind == Ctl.COMBO; }
        boolean enabled() { return !combo() || (combo != 0 && group.enabled); }

        void resetLayout() {
            System.arraycopy(home, 0, place, 0, place.length);
            shown = kind != Ctl.RSTICK;
            shape = icon = color = 0;
            fit = false;
            alpha = outline = 100;
            if (!combo()) {
                hold = false;
                label = null;
            }
        }
    }

    // La disposición tradicional: la de un mando, con todo a la vista. Sticks arriba a la izquierda y abajo a la derecha
    // (como la consola), la cruceta debajo del izquierdo, los cuatro botones arriba a la derecha, los gatillos en las
    // esquinas de arriba, − y + arriba en el centro con el menú entre ellos, y L3 / R3 al lado de su stick.
    static final float[][] HOME = {
        {0.12f, 0.46f, 1}, // LSTICK
        {0.73f, 0.78f, 1}, // RSTICK
        {0.26f, 0.79f, 1}, // DPAD
        {0.935f, 0.46f, 1}, // A
        {0.875f, 0.60f, 1}, // B
        {0.875f, 0.32f, 1}, // X
        {0.815f, 0.46f, 1}, // Y
        {0.16f, 0.10f, 1}, // L
        {0.84f, 0.10f, 1}, // R
        {0.05f, 0.21f, 1}, // ZL
        {0.95f, 0.21f, 1}, // ZR
        {0.42f, 0.07f, 1}, // MINUS
        {0.58f, 0.07f, 1}, // PLUS
        {0.045f, 0.70f, 1}, // L3
        {0.585f, 0.90f, 1}, // R3
        {0.50f, 0.07f, 1}, // MENU
        {0.34f, 0.07f, 1}, // MOD (the MOD UI: only there with Lua scripts installed)
        {0.69f, 0.36f, 1}, // COMBO1
        {0.69f, 0.56f, 1}, // COMBO2
        {0.62f, 0.36f, 1}, // COMBO3
        {0.62f, 0.56f, 1}, // COMBO4
        {0.55f, 0.36f, 1}, // COMBO5
        {0.55f, 0.56f, 1}, // COMBO6
        {0.48f, 0.36f, 1}, // COMBO7
        {0.48f, 0.56f, 1}, // COMBO8
    };

    private static final int LEGACY_COMBOS = 8;
    private static final Pattern COMBO_ID = Pattern.compile("COMBO(?:[1-8]|_[0-9a-f]{32})");

    // A button's look in the layout editor: its shape (0 its own) and an icon instead of its letters (0 none)
    static final String[] SHAPES = {"Its own", "Circle", "Rounded square", "Square"};
    // Plate colours a button can have instead of the game's wine (0), and their fills
    static final String[] COLORS = {"Wine (the game's)", "Black", "Crimson", "Navy", "Forest", "Purple", "Slate", "Clear"};
    static final int[] COLOR_FILLS = {0, 0xFF101010, 0xFF8A1420, 0xFF14285A, 0xFF1E4A22, 0xFF4A1E5A, 0xFF3C4650, 0x01000000};  // (clear: no plate, the edge only)
    static final String[] ICONS = {"None (letters)", "Arrow up", "Arrow down", "Arrow left", "Arrow right", "Star",
            "Diamond", "Shield", "Blade", "Crosshair", "Dash"};
    // Los botones del mando que pueden disparar un combo, en el orden en que el menú los recorre (0: ninguno).
    static final long[] PAD_TRIGGERS = {0, LSTICK, RSTICK, LSTICK | RSTICK, MINUS, PLUS, MINUS | PLUS, L | R, ZL | ZR, L | ZL,
                                        R | ZR, MINUS | L, MINUS | R, PLUS | L, PLUS | R};

    // Los toques
    boolean touchOn = true;     // los controles en pantalla (apagados: solo el botón del menú)
    int opacity = 70;           // %
    int size = 100;             // %
    int vibration = 2;          // 0 apagada, 1 suave, 2 media, 3 fuerte
    boolean slide = true;       // un dedo que pasa de un botón a otro suelta el primero y pulsa el segundo
    int touchDeadzone = 8;      // % del radio del stick táctil
    boolean stickPress = true;  // un toque corto en un stick es L3 / R3
    boolean cameraSwipe = true; // dragging on the game (away from the controls) turns the camera
    int swipeSpeed = 100;       // %: how far the camera turns for a drag
    final List<Control> controls = new ArrayList<>();
    final ComboGroup common = new ComboGroup("", true);
    final List<ComboGroup> groups = new ArrayList<>();
    private final java.io.File images;
    int imageVersion;  // goes up when a picture changes (TouchPad loads them again)
    boolean grid = false;  // the layout editor's grid: shown, and what's dragged snaps to it
    // Analog triggers count as L2 / R2 and a hat as the d-pad keys (android_main.cpp).
    final int[] mapKey = new int[BUTTONS.length];
    // El mando físico
    int padDeadzone = 12;   // % del recorrido del stick
    int trigger = 35;       // % del recorrido de un gatillo analógico desde el que cuenta como ZL / ZR
    int rightAxes = 0;      // 0 según el mando, 1 Z/RZ, 2 RX/RY (android_main.cpp: kAxes*)

    private final SharedPreferences prefs;

    Controls(Context context) {
        prefs = context.getSharedPreferences("controles", Context.MODE_PRIVATE);
        images = new java.io.File(context.getFilesDir(), "touch_images");
        groups.add(common);
        for (Ctl kind : Ctl.values()) {
            if (kind == Ctl.COMBO) break;
            controls.add(new Control(kind, kind.name(), HOME[kind.ordinal()]));
        }
        load();
        rescanImages();
    }

    Control control(Ctl kind) { return controls.get(kind.ordinal()); }

    void resetLayout() {
        for (Control c : controls) c.resetLayout();
    }

    String name(Control c) {
        if (!c.combo()) return label(c.kind);
        if (c.label != null && !c.label.isEmpty()) return c.label;
        boolean single = Long.bitCount(c.combo) == 1;
        int n = 1;
        for (Control other : controls) {
            if (other == c) break;
            if (other.group == c.group && (Long.bitCount(other.combo) == 1) == single) n++;
        }
        return (single ? "Button " : "Combo ") + n;
    }

    Control newCombo(ComboGroup group) {
        Control c = new Control(Ctl.COMBO, "COMBO_" + UUID.randomUUID().toString().replace("-", ""), comboHome(group));
        c.group = group;
        return c;
    }

    private float[] comboHome(ComboGroup group) {
        // When all positions have been used, reuse one from an inactive group first.
        float[] reusable = null;
        for (int slot = 0; slot < LEGACY_COMBOS + 12; slot++) {
            float[] p = slot < LEGACY_COMBOS ? HOME[Ctl.COMBO.ordinal() + slot]
                    : new float[] {0.69f - 0.07f * ((slot - LEGACY_COMBOS) % 6),
                                   0.24f + 0.44f * ((slot - LEGACY_COMBOS) / 6), 1};
            boolean taken = false, inUse = false;
            for (Control c : controls) {
                if (!c.combo() || Math.abs(c.place[0] - p[0]) >= 0.025f || Math.abs(c.place[1] - p[1]) >= 0.025f) continue;
                taken = true;
                inUse |= c.group == group || c.group == common || c.enabled();
            }
            if (!taken) return p;
            if (!inUse && reusable == null) reusable = p;
        }
        return reusable == null ? new float[] {0.5f, 0.5f, 1} : reusable;
    }

    void removeButton(Control c) {
        controls.remove(c);
        if (c.image) clearImage(c);
    }

    void removeGroup(ComboGroup group) {
        for (Control c : controls)
            if (c.group == group) c.group = common;
        groups.remove(group);
    }

    void bindComboKey(Control c, int key) {
        if (key != 0) {
            for (Control other : controls)
                if (other.group == c.group && other.comboKey == key) other.comboKey = 0;
        }
        c.comboKey = key;
    }

    // A control's name in the menus
    static String label(Ctl c) {
        switch (c) {
            case LSTICK: return "Left stick";
            case RSTICK: return "Right stick";
            case DPAD: return "D-pad";
            case MENU: return "Menu";
            case MOD: return "MOD UI";
            case MINUS: return "−";
            case PLUS: return "+";
            default:
                return c.name();
        }
    }

    private void load() {
        touchOn = prefs.getBoolean("tactil", touchOn);
        opacity = prefs.getInt("opacidad", opacity);
        size = prefs.getInt("tamano", size);
        vibration = prefs.getInt("vibracion", vibration);
        slide = prefs.getBoolean("deslizar", slide);
        touchDeadzone = prefs.getInt("zona_tactil", touchDeadzone);
        stickPress = prefs.getBoolean("toque_stick", stickPress);
        cameraSwipe = prefs.getBoolean("camera_swipe", cameraSwipe);
        swipeSpeed = prefs.getInt("swipe_speed", swipeSpeed);
        padDeadzone = prefs.getInt("zona_mando", padDeadzone);
        trigger = prefs.getInt("gatillo", trigger);
        rightAxes = prefs.getInt("stick_derecho", rightAxes);
        for (int i = 0; i < BUTTONS.length; i++) mapKey[i] = prefs.getInt("map_key" + i, 0);
        grid = prefs.getBoolean("grid", grid);
        String json = prefs.getString("layout_json", null);
        if (json != null) {
            try {
                fromJson(new JSONObject(json));
                return;
            } catch (JSONException ignored) {
                // Fall back to the previous preference format.
            }
        }
        loadLegacyLayout();
    }

    private void loadLegacyLayout() {
        for (int i = 0; i < LEGACY_COMBOS; i++) {
            long mask = prefs.getLong("combo" + i, 0);
            if (mask == 0) continue;
            Control c = new Control(Ctl.COMBO, "COMBO" + (i + 1), HOME[Ctl.COMBO.ordinal() + i]);
            c.combo = mask;
            c.comboPad = prefs.getLong("combo_mando" + i, 0);
            c.comboKey = prefs.getInt("combo_key" + i, 0);
            c.group = common;
            controls.add(c);
        }
        for (String item : prefs.getString("disposicion", "").split(";")) {
            String[] kv = item.split(":");
            if (kv.length != 2) continue;
            for (Control c : controls) {
                if (!c.id.equals(kv[0])) continue;
                try {
                    String[] v = kv[1].split(",");
                    c.place[0] = Float.parseFloat(v[0]);
                    c.place[1] = Float.parseFloat(v[1]);
                    c.place[2] = Float.parseFloat(v[2]);
                    c.shown = v.length < 4 || !v[3].equals("0");
                    if (v.length >= 7) {
                        c.shape = clampInt(Integer.parseInt(v[4]), 0, SHAPES.length - 1);
                        c.icon = clampInt(Integer.parseInt(v[5]), 0, ICONS.length - 1);
                        c.hold = v[6].equals("1");
                    }
                    if (v.length >= 9) {
                        c.alpha = clampInt(Integer.parseInt(v[7]), 10, 100);
                        c.color = clampInt(Integer.parseInt(v[8]), 0, COLORS.length - 1);
                    }
                    if (v.length >= 11) {
                        c.outline = clampInt(Integer.parseInt(v[9]), 0, 300);
                        c.fit = v[10].equals("1");
                    }
                } catch (RuntimeException ignored) {
                    // Keep defaults for the fields missing from an older or damaged layout.
                }
                break;
            }
        }
        for (Control c : controls) c.label = prefs.getString("label_" + c.id, null);
        if (prefs.getInt("layout_version", 1) < 2) control(Ctl.RSTICK).shown = false;
    }

    void save() {
        edit().apply();
    }

    // Written before returning (the app is going to the background, or the editor closed)
    void saveNow() {
        edit().commit();
    }

    private SharedPreferences.Editor edit() {
        SharedPreferences.Editor e = prefs.edit();
        e.putBoolean("tactil", touchOn).putInt("vibracion", vibration)
                .putInt("zona_mando", padDeadzone).putInt("gatillo", trigger).putInt("stick_derecho", rightAxes)
                .putBoolean("grid", grid);
        try {
            e.putString("layout_json", toJson().toString());
        } catch (JSONException ex) {
            android.util.Log.e("Controls", "Could not save layout", ex);
        }
        for (int i = 0; i < BUTTONS.length; i++) e.putInt("map_key" + i, mapKey[i]);
        return e;
    }

    java.io.File imageFile(Control c) { return new java.io.File(images, c.id + ".png"); }

    void setImage(Control c, android.graphics.Bitmap bitmap) throws java.io.IOException {
        images.mkdirs();
        java.io.File tmp = new java.io.File(images, c.id + ".png.new");
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(tmp)) {
            if (!bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, out)) throw new java.io.IOException("PNG");
        }
        if (!tmp.renameTo(imageFile(c))) throw new java.io.IOException("rename");
        c.image = true;
        imageVersion++;
    }

    void clearImage(Control c) {
        imageFile(c).delete();
        c.image = false;
        imageVersion++;
    }

    static boolean isControlId(String id) {
        if (COMBO_ID.matcher(id).matches()) return true;
        try {
            return Ctl.valueOf(id) != Ctl.COMBO;
        } catch (IllegalArgumentException unknown) {
            return false;
        }
    }

    // layout.json in the exported ZIP. Images stay in their own PNG files.
    JSONObject toJson() throws JSONException {
        JSONObject o = new JSONObject();
        o.put("format", "mhrise-touch-layout").put("version", 2);
        o.put("opacity", opacity).put("size", size).put("slide", slide).put("stickPress", stickPress)
                .put("cameraSwipe", cameraSwipe).put("swipeSpeed", swipeSpeed).put("touchDeadzone", touchDeadzone);
        JSONArray groupList = new JSONArray();
        for (ComboGroup group : groups)
            groupList.put(new JSONObject().put("name", group.name).put("enabled", group.enabled));
        o.put("comboGroups", groupList);
        JSONObject entries = new JSONObject();
        for (Control c : controls) {
            JSONObject e = new JSONObject();
            e.put("x", c.place[0]).put("y", c.place[1]).put("scale", c.place[2]).put("shown", c.shown)
                    .put("shape", c.shape).put("icon", c.icon).put("hold", c.hold).put("alpha", c.alpha)
                    .put("color", c.color).put("image", c.image).put("outline", c.outline).put("fit", c.fit);
            if (c.label != null) e.put("label", c.label);
            if (c.combo()) {
                e.put("buttons", c.combo).put("pad", c.comboPad).put("key", c.comboKey)
                        .put("group", groups.indexOf(c.group)).put("homeX", c.home[0]).put("homeY", c.home[1]);
            }
            entries.put(c.id, e);
        }
        return o.put("controls", entries);
    }

    void rescanImages() {
        for (Control c : controls) c.image = imageFile(c).isFile();
        imageVersion++;
    }

    java.io.File imagesDir() { return images; }

    void fromJson(JSONObject o) throws JSONException {
        if (!"mhrise-touch-layout".equals(o.optString("format"))) throw new JSONException("not a layout");
        JSONObject entries = o.getJSONObject("controls");
        opacity = clampInt(o.optInt("opacity", opacity), 20, 100);
        size = clampInt(o.optInt("size", size), 60, 160);
        slide = o.optBoolean("slide", slide);
        stickPress = o.optBoolean("stickPress", stickPress);
        cameraSwipe = o.optBoolean("cameraSwipe", cameraSwipe);
        swipeSpeed = clampInt(o.optInt("swipeSpeed", swipeSpeed), 25, 300);
        touchDeadzone = clampInt(o.optInt("touchDeadzone", touchDeadzone), 0, 50);

        controls.removeIf(Control::combo);
        groups.subList(1, groups.size()).clear();
        JSONArray groupList = o.optJSONArray("comboGroups");
        JSONObject first = groupList == null ? null : groupList.optJSONObject(0);
        common.enabled = first == null || first.optBoolean("enabled", true);
        if (groupList != null) {
            for (int i = 1; i < groupList.length(); i++) {
                JSONObject e = groupList.optJSONObject(i);
                groups.add(e == null ? new ComboGroup("Group " + i, false)
                        : new ComboGroup(e.optString("name", "Group " + i), e.optBoolean("enabled", false)));
            }
        }

        for (Control c : controls) {
            JSONObject e = entries.optJSONObject(c.id);
            if (e != null) readAppearance(c, e);
        }
        for (Iterator<String> ids = entries.keys(); ids.hasNext();) {
            String id = ids.next();
            if (!COMBO_ID.matcher(id).matches()) continue;
            JSONObject e = entries.optJSONObject(id);
            if (e == null || e.optLong("buttons", 0) == 0) continue;
            float[] home = id.length() == 6 ? HOME[Ctl.COMBO.ordinal() + id.charAt(5) - '1']
                    : new float[] {position(e, "homeX", 0.69f, 0.02f, 0.98f), position(e, "homeY", 0.36f, 0.03f, 0.97f), 1};
            Control c = new Control(Ctl.COMBO, id, home);
            c.combo = e.optLong("buttons");
            c.comboPad = e.optLong("pad", 0);
            c.comboKey = e.optInt("key", 0);
            int group = e.optInt("group", 0);
            c.group = group >= 0 && group < groups.size() ? groups.get(group) : common;
            readAppearance(c, e);
            controls.add(c);
        }
    }

    private static void readAppearance(Control c, JSONObject e) {
        c.place[0] = position(e, "x", c.place[0], 0.02f, 0.98f);
        c.place[1] = position(e, "y", c.place[1], 0.03f, 0.97f);
        c.place[2] = position(e, "scale", c.place[2], 0.5f, 2.5f);
        c.shown = e.optBoolean("shown", c.shown);
        c.shape = clampInt(e.optInt("shape", 0), 0, SHAPES.length - 1);
        c.icon = clampInt(e.optInt("icon", 0), 0, ICONS.length - 1);
        c.hold = e.optBoolean("hold", false);
        c.alpha = clampInt(e.optInt("alpha", 100), 10, 100);
        c.color = clampInt(e.optInt("color", 0), 0, COLORS.length - 1);
        c.label = e.isNull("label") ? null : e.optString("label", null);
        c.outline = clampInt(e.optInt("outline", 100), 0, 300);
        c.fit = e.optBoolean("fit", false);
    }

    private static float position(JSONObject o, String key, float fallback, float lo, float hi) {
        double value = o.optDouble(key, fallback);
        return Double.isFinite(value) ? (float) Math.max(lo, Math.min(hi, value)) : fallback;
    }

    private static int clampInt(int v, int lo, int hi) { return Math.max(lo, Math.min(hi, v)); }

    // The console buttons a touch button presses (0: a stick, the d-pad, the menu, or an empty combo)
    long buttons(Control c) {
        switch (c.kind) {
            case A: return A;
            case B: return B;
            case X: return X;
            case Y: return Y;
            case L: return L;
            case R: return R;
            case ZL: return ZL;
            case ZR: return ZR;
            case MINUS: return MINUS;
            case PLUS: return PLUS;
            case L3: return LSTICK;
            case R3: return RSTICK;
            default: return c.combo() && c.enabled() ? c.combo : 0;
        }
    }

    // A button that presses something by itself: it can have an icon or a label, tap to hold, a copy (not the sticks,
    // the d-pad or the menu)
    static boolean isButton(Control c) {
        return c != null && !isStick(c) && c.kind != Ctl.DPAD && c.kind != Ctl.MENU && c.kind != Ctl.MOD;
    }

    static boolean isStick(Control c) { return c.kind == Ctl.LSTICK || c.kind == Ctl.RSTICK; }

    static boolean styled(Control c) {
        return c.shape != 0 || c.icon != 0 || c.hold || c.color != 0 || c.label != null || c.image || c.outline != 100;
    }

    // Controller chords with more buttons take precedence; ties follow group order.
    long[] padCombos() {
        long[] out = new long[(controls.size() - Ctl.COMBO.ordinal()) * 2];
        int n = 0;
        for (boolean two : new boolean[] {true, false}) {
            for (ComboGroup group : groups) {
                if (!group.enabled) continue;
                for (Control c : controls) {
                    if (c.group != group || !c.enabled() || c.comboPad == 0) continue;
                    if ((Long.bitCount(c.comboPad) > 1) != two) continue;
                    out[n++] = c.comboPad;
                    out[n++] = c.combo;
                }
            }
        }
        return Arrays.copyOf(out, n);
    }

    // Keys shared across groups resolve to the first enabled group in the list.
    long[] padMapping() {
        long[] out = new long[(BUTTONS.length + controls.size() - Ctl.COMBO.ordinal()) * 2];
        int n = 0;
        for (int i = 0; i < BUTTONS.length; i++) {
            if (mapKey[i] == 0) continue;
            out[n++] = mapKey[i];
            out[n++] = BUTTONS[i];
        }
        Set<Integer> bound = new HashSet<>();
        for (ComboGroup group : groups) {
            if (!group.enabled) continue;
            for (Control c : controls) {
                if (c.group != group || !c.enabled() || c.comboKey == 0 || !bound.add(c.comboKey)) continue;
                out[n++] = c.comboKey;
                out[n++] = c.combo;
            }
        }
        return Arrays.copyOf(out, n);
    }

    // A controller key's name in the menu ("A", "L1", "Start", "D-pad up"…)
    static String keyName(int keycode) {
        switch (keycode) {
            case android.view.KeyEvent.KEYCODE_DPAD_UP: return "D-pad up";
            case android.view.KeyEvent.KEYCODE_DPAD_DOWN: return "D-pad down";
            case android.view.KeyEvent.KEYCODE_DPAD_LEFT: return "D-pad left";
            case android.view.KeyEvent.KEYCODE_DPAD_RIGHT: return "D-pad right";
            case android.view.KeyEvent.KEYCODE_BUTTON_THUMBL: return "Left stick press";
            case android.view.KeyEvent.KEYCODE_BUTTON_THUMBR: return "Right stick press";
            case android.view.KeyEvent.KEYCODE_BACK: return "Back";
            default:
        }
        String s = android.view.KeyEvent.keyCodeToString(keycode);
        if (s.startsWith("KEYCODE_")) s = s.substring(8);
        if (s.startsWith("BUTTON_")) s = s.substring(7);
        if (s.length() <= 2) return s;
        return s.charAt(0) + s.substring(1).toLowerCase(java.util.Locale.ROOT).replace('_', ' ');
    }
}
