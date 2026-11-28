# GTA3MP — Claude Code project guide

## 1. Overview
Multiplayer mod for **GTA III Android v1.9, arm64-v8a** (`libR1.so`, War Drum port), built like
SA-MP Mobile: our `libgta3mp.so` is injected into the user's APK, hooks the game and talks to our
UDP server. Current version **0.5.9** (RP + DM game mode in Lua, vehicle/passenger/damage/weapon/wanted sync,
skins shop, house interiors, roles, custom overlay UI, 3D markers, autostart, swipe camera).
- The user communicates in **Russian** and expects a built, signed, ready-to-install APK.
  After every change bump `VERSION_NAME` in `build.py` **and** `MP.VERSION` in `MP.java`.
- No game files in git. `build.py <apk>` patches the APK the user supplies.
  The supported `libR1.so` sha256 is `KNOWN_LIBR1_SHA256` in `build.py`.

## 2. Build & test
```bash
python3 build.py path/to/GTA-III-v1.9.apk   # output/GTA3MP-v<ver>.apk, gta3mp-server,
                                           # GTA3MP-Server-Windows-v<ver>.zip (needs mingw-w64)
python3 tests/run_tests.py                 # test_net, test_bot, test_client, test_upnp, test_rp, test_skins
```
Tools: Java 17+, openssl, gcc, Android NDK r27c (`/opt/ndk/android-ndk-r27c`, `$ANDROID_NDK_HOME`,
or `tools/fetch_tools.py --ndk`). `tools/fetch_tools.py` fetches smali/baksmali/d8/apksig and the
AOSP testkey into `tools/cache/` (git-ignored).

## 3. Invariants (DO NOT BREAK)
1. **Signing key** = public AOSP `testkey` (cert sha256 `A40DA80A…F5DC`), same as the user's
   "GTA-III-v1.9-patched" APK, so updates install in place and keep `Android/data` game files.
   The build verifies the signature with apksig and fails if the cert differs.
2. **Injection**: `GTA3.<clinit>` calls `MP.loadNative()` right after loading `R1` (installs the
   Java crash handler, loads libgta3mp.so, never throws); `GTA3.onCreate` calls
   `com.gta3mp.MP.onCreate(Activity)` before its final `return-void`. `patch_smali` asserts the
   exact patterns. `lib/armeabi-v7a` is removed (MP is arm64 only).
3. **Hooks** are GOT (JUMP_SLOT) patches in libR1: `CGame::Process` (game tick → `mp_frame`) and
   `CHud::Draw` (overlay). Only hook functions whose callers go through the PLT (check with
   objdump: some intra-library calls are direct `bl`). Restore the page protection read from
   `/proc/self/maps` (16 KiB pages may mix RELRO and .data).
4. **Offsets** in `client/native/game.h` are for v1.9 arm64 only; each one names the instruction
   it was derived from. Ped pool entry size is 0x798; free-slot flag is bit7 of the pool flags.
5. **Remote players** are `CCivilianPed` with a private vtable copy (slot 9 ProcessControl →
   `CPed::ProcessControl`, no civilian AI), `m_nCreatedBy = 2` (mission) so population code
   won't delete them. Every frame `ped_alive()` validates the pointer against the ped pool and
   our vtable — never call into a ped that failed this check (save loads delete entities).
6. **Threads**: `mpn_tick`/`mpn_remote[]` are touched under `g_tick_mu` (game thread + the
   keep-alive thread that ticks while the game loop is paused). Java calls only the
   thread-safe `mpn_configure/mpn_disconnect/mpn_send_chat`.
7. **Protocol** (`shared/protocol.h`): bump `GTA3MP_PROTO_VERSION` on any incompatible change;
   `_Static_assert`s pin the struct sizes. Server and client must be rebuilt together.
8. **Class-type arguments**: game functions taking a class "by value" (mangled `E5CRGBA`) may in
   fact take a pointer (non-trivial copy ctor ⇒ indirect passing). Check the callee's disassembly
   before declaring the prototype (`CFont::SetColor` does `ldrb w9,[x0]`; the 0.1.0–0.1.4 crash).
9. Java is compiled against hand-written stubs in `client/stubs` (exact framework signatures,
   never packaged) and dexed with d8 into `classes2.dex`.
10. **Server portability**: `server/platform.h` (POSIX + Winsock), `server/upnp.c` (SSDP/SOAP IGD,
   env `GTA3MP_UPNP_LOCATION`/`GTA3MP_PUBLIC_IP_URL` overrides for tests). Windows launcher
   `.bat`/`README.txt` in `server/windows/` are UTF-8 with CRLF and start with `chcp 65001`.
   wine does not run in the cloud container, so the .exe is only cross-compiled there.
   With `-upnp` the socket is bound to the router-facing address (`upnp_t.local_ip`), not
   INADDR_ANY: with a VPN/second adapter on the host, Windows otherwise sends replies through it
   and the player's NAT drops them (seen as JOIN → 10 s timeout loops). `-bind ip` forces it.

11. **Free roam (online mode)**: `nativeSetFreeroam(1|2)` arms it; on the first frame with a new
   player ped `freeroam_takeover()` deletes a running cutscene, teleports to the Portland
   hospital/police restart point (coords from the game's main.scm, opcodes 016C/016D), restores
   camera/fade/HUD/controls (`CPlayerInfo::MakePlayerSafe(false)` + CPad+0xdf = 0) and registers
   the restart points; from then on `hook_CTheScripts_Process` skips all story scripts for that
   ped. Story mode (0) leaves the game untouched.

12. **Protocol v2**: everything except SYNC/roster goes through the reliable ordered channel
   (`shared/reliable.h`, cumulative acks, `RPC_C_*`/`RPC_S_*` ids in protocol.h). JOIN carries a
   random session id: a new id from a known address = fresh session (old one dropped), so the
   seq counters never desync. Chat is `RPC_C_CHAT`/`RPC_S_CHAT` (u32 RRGGBBAA colour).
13. **Server scripting**: `server/script.c` embeds Lua 5.4 (`server/lua/`, vendored, MIT) with
   SA-MP-like natives/callbacks; game modes live in `server/gamemodes/<name>/` with data in
   `data/*.lua` (never packaged). Global markers 0..399 are kept by the core and sent on join;
   per-player markers are 400..511.
14. **Client RPCs**: `client/native/rpc_client.c` records RPCs on the ticking thread and applies
   them on the game thread (money = CPlayerInfo+0xd0/+0xd4 every frame, radar blips via
   `CRadar::SetCoordBlip` for the 20 nearest markers, z <= -99 = find ground when near).
   Dialogs, game text and chat are drawn by Java (Cyrillic): `nativePollUi`, `nativeChatLines`.

15. **Skins** (protocol v3: `mp_state.model` is a skin id from `shared/skins.h`; keep
   `gamemodes/rp/skins.lua` in sync — test_skins checks it). Local: what CPed::Undress/Dress do
   (not exported in v1.9): CWorld::Remove, vtable DeleteRwObject (slot 7), then regular ped skins
   switch the ped to their model index; special characters only: RequestSpecialModel(MI_PLAYER,
   dff) — ONLY for names found in `*CStreaming::ms_pExtraObjectsDir` (`CDirectory::FindItem`);
   regular peds are not in it and an unknown name crashed in CdStreamRead (0.3.0) —,
   the mobile version removes the old model itself —, LoadAllRequestedModels,
   check `ms_aInfoForModel[mi].loadState` (+0x10, stride 0x20; falls back to "player"), vtable
   SetModelIndex (slot 4), CWorld::Add. Vtable slots are indexed from the vptr (`vt[slot]`), the
   copied tables from their start (`tbl[2 + slot]`). Remote special skins share the 4 special
   slots (models 26..29) by refcount; regular ones stream by index.
16. **3D markers**: the game draws cylinders only for contact-point blips, so
   `rpc_client.c` calls `C3dMarkers::PlaceMarkerSet` (type 4 = cylinder) every frame from the
   CGame::Process hook. Nametag bars use `CSprite2d::DrawRect(CRect const&, CRGBA const&)`,
   CRect memory order = left, bottom, right, top (`RECT()` macro).
17. **UI** (`client/java/com/gta3mp/Ui.java`): no Android dialogs (they steal focus and pause
   the game) — overlay panels on the content view; server list rows support "left\tright".
   RPC payload max 1400 bytes: split long lists into categories.

18. **Markers & action button (0.4.0)**: global markers (< 400: houses, shops, gangs) never send
   MARKER_IN by walking in; `rpcc_marker_prompt()` exposes the one the player stands in and Java
   shows "Действие" → `nativeMarkerAction()`. Personal markers (>= 400: job, GPS, interior
   exit/menu) stay automatic. Server dialogs are shown only while `nativeGameRunning()`;
   `Ui.Panel.show()` never opens the keyboard by itself (it blocked skipping the intro).
19. **Roles**: roster `role` (MP_ROLE_OWNER = gold nick + DrawRect crown, ADMIN = red). The RP
   mode makes `CFG.owner` ("rommy") the owner; admins come from the console/data.
20. **Autostart** (optional GOT hook `CMenuManager::Process`): when Java arms it (online mode,
   pref `autostart`), the game is not running yet and `FrontEndMenuManager+0x115` (m_bMenuActive)
   has been set for 1.5 s, it calls `DoSettingsBeforeStartingAGame(&FrontEndMenuManager)` once
   (what "New game" does). Stage "autostart" in a crash report turns the pref off.
21. **Modern camera** (optional GOT hook `CPad::UpdatePads`): sets `CCamera::m_bUseMouse3rdPerson`
   (the mobile game clears it at start: ControlMethod 1) and ALWAYS overwrites
   `CPad::NewMouseControllerState` x/y (+8/+0xc) with our swipe deltas (the touch screen feeds a
   fake mouse too). Sanitises TheCamera+0x1a0/+0x1a4 mouse accel. Java swipe zone
   (middle-right, `nativeLookActive()` decides: on foot, in game, not paused; otherwise the touch
   falls through to the game).
22. **Reconnect**: LOST keeps sending JOIN; with no packet on the socket for 4 s a fresh socket
   is opened (new NAT mapping); DENY_BAD_NICK after a successful session is transient (the old
   session is still on the server for a few seconds).

23. **Protocol v5**: `mp_state` is 88 bytes (vehicle pose/turn/health/colours, wanted, ammo, aim,
   seat/veh_owner, flags FIRING/PASSENGER/WRECKED). Reliable RPCs up to 4000 bytes are split into
   900-byte fragments (`REL_MORE`): mobile networks drop ~1500-byte UDP packets.
24. **Vehicles**: each remote driver gets a local copy (`CVehicle::operator new` + `CAutomobile`/`CBoat`
   ctor, created-by mission, doors locked, `+0x29c/+0x2a8/+0x2d0`), posed every frame from the state;
   the remote ped is put in with `CPed::WarpPedIntoCar` (objective `+0x1b0` = 0xf driver / 0xe
   passenger) and the car status restored afterwards (warp sets PLAYER/PHYSICS by ped type). Out of a
   car = `unseat()` (null seat pointers, `PruneReferences` on both) + respawn. Copies are deleted
   with `CWorld::Remove` + vtable[1]; never while the local player sits in one (`g_orphan`).
   Wrecked flag -> `BlowUpCar` once. Local passenger: "Сесть пассажиром" button.
25. **Damage**: GOT hook `CPed::InflictDamage`. Hits by the local player (or its car with a weapon,
   not RAMMED/RUNOVER) on a remote copy -> `RPC_C_HIT`; copies never take local damage; drawn shots
   of copies never hurt the local player. Victim applies `RPC_S_HIT` via the original
   InflictDamage (attacker copy as culprit) and reports the killer in `RPC_C_DEATH`. Remote deaths
   are shown with InflictDamage(1000) on the copy. Weapons: stream `CWeaponInfo+0x4c` model first.
26. **Server robustness**: nick taken from the same IP = takeover, else `DENY_NICK_IN_USE` (client
   keeps retrying); RPC queue overflow -> `@rejoin` kick (client rejoins at once); 30 s server
   timeout; socket re-opened if its address vanished; UPnP renewed every 10 min; Windows QuickEdit
   off. LAN discovery (`PKT_C_DISCOVER` broadcast) when the typed public IP does not answer.
27. **Data mods**: `client/assets/gta3mp/handling.cfg` (GTA 4 driving + Kuruma police/taxi) and
   `carcols.dat` (game data from the user's mods: git-ignored, packaged only if present) are copied
   by `DataMods` into `<files>/GTA3/data` (originals kept as `.orig`).
   `build.py --suffix RUS` builds from the Russian translated APK (libR1 sha in
   `KNOWN_LIBR1_RUS_SHA256`: same code, other .data).

28. **0.5.1**: radar/map entity blips for remote peds (`CRadar::SetEntityBlip`, ped ref);
   car view via GOT hooks `RwFrameUpdateObjects` (camera frame: TheCamera+0x7f0 -> RwCamera,
   parent +8, modelling matrix +0x20) and `CDraw::SetFOV`; melee crosshair at
   TheCamera+0x1a8 (CHairMult); split touches. Own cars (`RPC_S_SPAWN_CAR`, `make_car`) and the
   showroom (`RPC_S_DEALER`: preview car + `SetCamPositionForFixedMode`/`TakeControlNoEntity`).
   Lua: /give (console + admin), /tp /goto /ban /unban /heal /a, `/admin` panel, anticheat
   (speed/teleport/health/damage), bans in data/bans.lua. PC-style pause menu overlay in Java
   (`nativePauseMenu`, resume = `RequestFrontEndShutDown` from the menu hook), menu art from
   `client/branding/menu_bg.jpg`. `--rus <apk>` puts only the translation (french.gxt slot,
   fonts.txd, libR1 .data) into the user's APK. `client/server.txt` / `--server` = default server.
   Windows: install_autostart.bat (scheduled task + hidden run + power settings), `-ddns url`.

29. **Touch routing (0.5.2)**: the game takes touches for the whole window, so a look view never got
   a second finger. `TouchRouter` wraps the window callback (java.lang.reflect.Proxy over
   `Window.Callback`): a finger going down in the look area (when `MP.lookAllowed()`) is cut out of
   the MotionEvents passed on (actions renumbered, POINTER_DOWN/UP -> DOWN/UP when it is the only
   other finger); everything else reaches the game unchanged. Since 0.5.5 the look finger is
   claimed by dragging (> 28 dp) anywhere in `lookArea` (all but the stick corner and the
   bottom-right buttons): the game got its DOWN, so it gets POINTER_UP (or CANCEL when it was the
   only finger) at the moment of the claim; taps/holds on game buttons are untouched.
   0.5.7: a finger that is NOT on a game button/HUD element becomes the look finger at once
   (`nativeGameButtonAt` -> `Touchscreen::GetButtonAt/GetHUDElementAt(&GTouchscreen, x, y)`,
   32 = none). `GTouchscreen` is a `Touchscreen*` (HandleExit: `ldr x19,[x20]; delete`) — 0.5.8
   passed its address as `this` and crashed in GetButtonAt. A crash there sets pref
   `button_probe` = 0 (drag-to-claim fallback). Java warns about the server version only when
   the 0.x line differs.
31. **Nicks**: `mp_nick_bad_word()` (shared/protocol.h, leetspeak-normalised) -> `DENY_NICK_WORD`;
   Java explains refusals in Russian (`nativeConnState` = status*100 + reason, `nativeNickCheck`).
   Aiming: CHairMult is set to the screen centre while aiming (`aim_mult`), camera only shifted to
   the shoulder (no forward move: 0.5.4 went through the player). Admin 🛡 pill left of "Чат",
   shown to the owner only (role 2); `/admin` panel needs admin level 4 (= CFG.owner).
   The server passes `-DGTA3MP_VERSION` to Lua as `SERVER_VERSION`; the welcome line says
   "(сервер X)" and Java warns when it differs from MP.VERSION (old server = missing commands).

30. **Aiming (0.5.4)**: Java button with the game's own icon (`assets/es2/lockon.png`), shown on
   foot with any weapon; TouchRouter claims its finger. Guns/throwables (slot >= 2): our SA-style
   aim — camera frame forward + over the right shoulder, FOV 52 (SetFOV hook), ped faces the camera
   yaw, Java crosshair (white dot with a black edge, ring for the shotgun) only while held
   (`nativeCrosshair`: bit 29 shotgun, x bits 15..28, y bits 0..14, CHairMult scaled by
   tan35/tan26). The target key is NOT pressed for guns (it switched to 1st person). Melee: GOT hook
   `CPad::GetTarget` returns 1 while held = the game's own melee lock-on. The game's mouse-camera
   crosshair is hidden: during CHud::Draw the GOT hook `CCam::Using3rdPersonMouseCam` returns 0.
   Lock-on for guns (`FindWeaponLockOnTarget`) only runs when `m_bUseMouse3rdPerson` is 0.
   Car view: vertical swipe = `g_car_pitch` applied to the camera frame.

## 4. Diagnostics
Crash bisecting on the device: `build.py <apk> --variant resign|no32|nohooks|full` builds
`output/GTA3MP-test-<variant>.apk`, each adding one change on top of the previous one.
Crashes: `client/native/crash.c` (signals) and `MP.installCrashHandler` (Java) write
`<files>/gta3mp_crash.txt` with signal, pc/lr as lib+offset and the last `STAGE()`; the next start
shows it (immediately) and offers safe mode (`gta3mp_safemode` file → JNI_OnLoad installs no hooks).
A pending (unshown) crash report also forces safe mode for that run (`nativeIsSafeMode()==2`), so a
crash loop always ends in a run that can show the report. Public copies of the crash report and
the log go to `/storage/emulated/0/Download/` (Android/data is hidden from file managers). While the
client is offline (MPN_OFF) `mp_frame`/overlay do not touch the game at all.
Client log: `<getExternalFilesDir>/gta3mp.log` (= `Android/data/com.rockstar.gta3/files/`) and
logcat tag `GTA3MP`. Server logs joins/leaves/chat to stdout. `gta3mp-server -bot` adds a
circling test player for single-device testing.

## 5. Roadmap
0.2 vehicles (driver sync via CAutomobile), weapons (model streaming + SetCurrentWeapon),
0.3 damage/death sync, spawn points, disable story scripts/traffic for a free-roam mode,
in-game chat input, server-side scripting.
