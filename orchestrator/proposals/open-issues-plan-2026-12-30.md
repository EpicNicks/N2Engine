# Open issues, 2026-12-30: plan, decisions, designs

The goal run for engine #627, #614, #606, #422, #149 and frontend #105, #111. The owner's answers were given on
2026-12-30, before the work started; what came up later is under "Design decisions" and "Deferred".

## Order

1. The macOS player configures again (#625's fix).
2. Editor manual for frontend #126; a .NET step in the workflow of `n2build apple-workflow`.
3. #627: manifest parts and `pluginSettings`.
4. #627: `post_event`, settings and the platform table.
5. #627: Android.
6. #627: iOS.
7. #614 in the editor, local projects.
8. #614 on remote hosts (protocol 1.53.0).
9. #606 on phones.
10. Frontend #111 and #105 against their acceptance lists.
11. Automated passes for #606, #422, #149, and one checklist.

## The owner's decisions

**Working rules**
- Merge when every check is green and a subagent review has no serious finding open. Docs-only PRs do not wait for CI.
- No engine builds on the owner's PC. CI builds; its packages may run there. The Apple jobs are started by hand.
- #606, #422 and #149 stay open: automated results in a comment, the rest in one checklist.

**Settings of a plugin (#627)**
- `build.targets.<target>.pluginSettings.<plugin>.<key>`, and `build.pluginSettings.<plugin>.<key>` for every target. The
  target's value wins. The plugin declares only the key.
- Text only. A missing required value fails a build. The editor's Play is no build: it warns, naming the key, and the
  plugin still loads. A value that no plugin declares is reported.
- A plugin reads its own settings at run time through one host function behind a feature bit: read-only, UTF-8, the value
  already resolved for the running target, from the entry function on, main thread only. "Not set" differs from empty.
- Documented: values ship in the game and are no secrets; they can differ per platform, so no simulation state may depend
  on them.

**Events (#627)**
- `int (*post_event)(void *context, const char *name, const void *data, uint32_t size)`: any thread; copies; 0, or non-zero
  when refused. Scripts: `Plugins.Get("admob"):On("closed", function(data) ... end)`, on the main thread at the start of
  the next frame.
- In the order posted, with limits on an event's size and the queue's length. A full queue refuses; it never blocks.
- They wait while something covers the game, and arrive when the game has paused its own clock. A late call at shutdown is
  refused safely. Not part of rollback. A feature bit.
- Long-lived threads are allowed when they call only `post_event` and `log`, so `log` becomes thread-safe.
- Documented: an event is never a purchase's only record; a store plugin also has a "what does this player own?" function.

**SDKs (#627)**
- Android: Google's repository, Maven Central, and `.aar`/`.jar` files in the plugin's folder. No repositories named by a
  plugin for now. Exact versions. Transitive dependencies are locked too, with checksums, in a file committed with the
  game; a change fails the build and names the library.
- iOS: frameworks in the plugin's folder, or at a path the developer sets on their machine. A missing one fails the build
  and says where to get the SDK. One put into the plugin's folder is not reported as a change to the plugin. Apple's own
  frameworks by name only. No CocoaPods, no Swift packages.

**Plugins from the editor (#614)**
- Local projects: the official list, and any git address with a warning that shows the address and the exact commit and
  says that the plugin is native code with full access to the computer once built or loaded. Adding never builds.
- Remote hosts: a new flag, `--allow-plugin-changes`, off by default, for add, update and remove together. It grants
  nothing else: loading needs `--allow-plugins`, building `--allow-builds`, and the editor says which is missing. With
  `--build-owner`, that user only.
- The client sends a name and a version, never an address; the host decides what is official. A plugin whose recorded
  source is not the official repository is not updated on a remote host; removing it is fine.
- Each change is logged: user, plugin, version, commit.

## Design: #627

`n2plugin.json` gains optional parts; without them nothing changes:

```json
{
  "settings": { "adAppId": { "description": "The AdMob app id", "platforms": ["android", "ios"], "optional": false } },
  "android": {
    "dependencies": ["com.example:sdk:1.2.3"],
    "libraries": ["android/libs/sdk.aar"],
    "javaDirs": ["android/java"],
    "manifest": "android/AndroidManifest.xml"
  },
  "ios": {
    "infoPlist": "ios/Info.plist",
    "resources": ["ios/Sdk.bundle"],
    "frameworks": [{ "name": "Sdk.xcframework", "path": "ios/Sdk.xcframework", "sdk": "SDK_DIR", "embed": true, "from": "https://..." }]
  }
}
```

- `${adAppId}` in the plugin's Android manifest and `Info.plist` is the game's value.
- Android: n2build writes one library module per plugin that has an `android` part into the Gradle tree. Gradle's manifest
  merger merges. Paths stay inside the plugin's folder (the rules of `runtimeFiles`).
- iOS: n2build merges the plists before CMake runs. The same key with two values fails and names both plugins (or the
  player); arrays are joined without duplicates.
- Platform table: `n2_host.get_platform`, with the `JavaVM` and activity on Android, the window and root view controller on
  iOS, and "not available" elsewhere.
- A window that covers the game (another activity, a full-screen view controller) pauses it and its sound.

## Design: #627, the host's functions

**`n2_host`** gets three functions, each behind a feature bit:

```c
/* N2_FEATURE_SETTINGS 512u: UTF-8, zero-terminated, the host's, valid until the process ends. NULL: not set. */
const char *(*get_setting)(void *context, const char *key);
/* N2_FEATURE_POST_EVENT 1024u: any thread. 0, or non-zero when refused. */
int (*post_event)(void *context, const char *name, const void *data, uint32_t size);
/* N2_FEATURE_PLATFORM 2048u: 0, or non-zero where there is nothing to tell (every platform but Android and iOS). */
int (*get_platform)(void *context, n2_platform *platform);

typedef struct n2_platform
{
    uint32_t struct_size;     /* the plugin sets it */
    uint32_t kind;            /* N2_PLATFORM_ANDROID or N2_PLATFORM_IOS */
    void *java_vm;            /* Android: JavaVM * */
    void *activity;           /* Android: jobject, a global reference, valid until the activity is destroyed */
    void *window;             /* iOS: UIWindow *, not retained */
    void *view_controller;    /* iOS: its root UIViewController *, not retained */
} n2_platform;
```

- **Which target runs:** a package's `project.n2proj` gets `"packagedTarget": "<target>"` in `build`, put in by n2build
  without touching the rest of the text, and only when the project has `pluginSettings`. The engine reads
  `build.targets.<packagedTarget>.pluginSettings` over `build.pluginSettings`. Without the key (the editor's Play, a player
  started on a project folder) the target is the system's: `windows`, `linux`, `macos`, `android`, `ios`, `web`. A project
  that has the key itself is an error in n2build.
  Both ways of packaging do it (`cookPack`, `copyGameData`). `n2build build --target web --pack folder` ships the project's own
  file, where the fallback is right.
- **The feature bit decides, never `struct_size`:** on a 32-bit system `get_setting` lands in what was padding at the end of
  the older table, so `struct_size` seems to cover it. The header says so, and the C++ and C# layers do it. `get_platform`
  writes no more than the `struct_size` it was given and refuses one that is too small.
- **The values** are copied into the plugin's record before its entry function runs, under the name the project lists.
- **Play's warning:** the editor host reads `settings` of `plugins/<name>/n2plugin.json` and logs a warning for each
  required key without a value on this system. The plugin still loads. The play
  host logs it (`ServerLog::PublicWarn`, which every role sees), since it reads the project anew at each Play.
- **Events:** one queue for all plugins, so the order is that of the posts. An event has a name (a function name's rules)
  and at most 64 KiB; a plugin has at most 1024 events and 4 MiB waiting. The first refusal is logged. `Application::Tick`
  delivers what is there when the frame starts; what a callback posts comes in the next frame.
- **They wait for the scene:** delivery starts at the first frame after the scene has attached what it was loaded with
  (`Scene::ProcessAttachQueue`, which a network mode runs in a tick), so a script that subscribes in `OnAttach` misses
  nothing that came while the scene was loading. An event that nobody listens to is dropped.
- **A host that edits runs no frames**, so it refuses every event, without a log line.
- **Lua:** `local id = plugin:On("closed", function(data) ... end)`, and `plugin:Off(id)`. `data` is a string, `""` when
  there is none. A plugin's own function called `On` or `Off` wins. A callback ends with the component that made it,
  one made inside a callback included, and is let go at the next `On` or delivery. `Application::Shutdown` and `LuaRuntime::Destroy` drop them all.
- **Threads:** `log` and `post_event` from any thread. `Application::Shutdown` empties the
  queue, and every post is refused until the next `Init`. `log` goes to the Logger, which has its own lock and takes nothing
  more once its statics are about to go, also in an exit without a `Shutdown`. The name in a log line is one that never
  changes while it is read.
- **C++ and C#:** `n2::Setting`, `n2::Platform` and `plugin.ForAnyThread()`, a copyable object with `Post` and `Log`
  (`n2::detail::host` is only right on the engine's thread when several plugins share one program); in C# `Engine.Setting`,
  `Engine.PostEvent` and `Engine.Platform`.
- **The activity** can be destroyed and made again while the process and the plugin live on, so a plugin asks each time.
  The player attaches its game thread to the Java machine for its whole life and clears the platform when it ends. A plugin
  that uses the activity later or on another thread takes a global reference of its own, and never makes the game's
  thread wait for the UI thread: when the activity ends, the UI thread waits for the game's.

## Design: #627, Android

`n2plugin.json`'s `android` part: `dependencies` (exact Maven coordinates), `libraries` (`.aar` and `.jar` files in the plugin's
folder), `javaDirs`, `manifest`, `namespace`. Each is optional.

- **What n2build gives Gradle:** one JSON file in the build tree (`n2plugins.json`), read by the template's `settings.gradle`,
  `app/build.gradle` and a new `plugin/build.gradle`. No Gradle code is generated from a plugin's text. Without such a plugin
  the file is not there and the template does what it did. The file and the modules' folders are made anew for every build.
- **Modules:** a plugin with Java folders or a manifest is a library module, `:n2plugin-<name>`. Gradle's merger puts the
  manifests together and names the file that clashes. The module's namespace is `namespace`, else
  `com.n2engine.plugin.<name>` with `_` for a `-`; two plugins with one namespace fail the build. Java folders are checked file
  by file: nothing may lead outside the plugin, and a Kotlin file is an error, because it would be left out silently.
- **Libraries and dependencies** go on the app (`implementation files(...)`), and on the modules only to compile against
  (`compileOnly`): a local `.aar` can't be inside a library module.
- **`${key}` in a manifest** is the plugin's setting, from the module's own `manifestPlaceholders`, so two plugins may use one
  key. A manifest inside an SDK's `.aar` gets the app's: there a key that two plugins set differently is not set, and Gradle
  names it if an SDK needs it. A setting called `applicationId`, `packageName` or `n2...` is refused for such a plugin.
- **Exact versions:** `group:name:version`; no `+`, range, `latest.*` or `-SNAPSHOT`.
- **The lock** is a check of n2build's and not Gradle's dependency verification. That one covers everything Gradle downloads, its
  Android plugin and that one's per-system tools too, so a file written on Windows fails on Linux.
  `plugins/n2plugins.android.lock.json` holds every library of the app, the engine's own included, with the SHA-256 of its
  file: the debug and the release classpath, what the modules compile against, and the plugins' own `.aar` and `.jar` files.
  In the same Gradle run as the build, a task that every module's `preBuild` waits for resolves and hashes them, compares, and
  fails on any difference: a library that is new, gone, or has another version or checksum, or no lock at all. n2build names
  each one. `--accept-dependencies` writes the list. The first acceptance trusts what the repositories give.
- **`plugins add`** lists the dependencies and libraries.
- **Pause:** the game's sound stops with its frames when the player is paused (`ALC_SOFT_pause_device`), on Android and iOS.
- **Test:** a made-up SDK, compiled in CI to an `.aar` with a translucent activity, a `meta-data` entry and a callback on the UI
  thread, and a small library from Maven Central that brings another. The plugin starts the activity through `get_platform`;
  the emulator must log the setting read back from the manifest, the event after the activity closed, a frame count that did
  not grow while it covered the game, and the sound's pause. Also in CI: no lock, a changed `.aar` and a changed version each
  fail and name the library; and the signed release build and its AAB hold the SDK.

## Design: #627, iOS

`n2plugin.json`'s `ios` part: `infoPlist`, `frameworks`, `systemFrameworks`, `resources`. Each is optional. The plugin's own C++
and Objective-C stays in its `CMakeLists.txt`, as now. A subagent disagreed with the first version; its ten points are in here.

- **What n2build gives CMake:** one JSON file in the build tree, read with `string(JSON)` by `players/ios/CMakeLists.txt`. No
  plugin text becomes CMake code. Its hash is a configure option, so a change configures again, and an app of the build before
  is then deleted, because Xcode leaves what is no longer a resource in it.
- **`infoPlist`:** a file, an XML property list whose top level is a dictionary. n2build merges those of all plugins: lists are
  joined without repeats, dictionaries are merged by the same rule, equal values are fine, and anything else set twice fails the
  build with the key and both plugins. Refused: the player's own keys, those Xcode writes, those that would change how the app
  starts (`UIApplicationSceneManifest`, `UIMainStoryboardFile`, `NSPrincipalClass`). `${key}` in a text is the plugin's setting,
  by the rules of the Android manifest; no `$(` or `${` may be left, since Xcode expands those.
- **`frameworks`:** `{"path": "Frameworks/DemoAds.xcframework", "from": "https://..."}`. n2build takes the one in the plugin's
  folder, else one of that file name in a folder the developer names on their machine: `frameworkFolders` in the user's
  `n2build.json`, or `N2BUILD_FRAMEWORK_DIRS`. Without either the build fails and says where to get it (`from`). Of an
  `.xcframework` the slice is chosen by its `Info.plist` (platform, variant, architecture); one with a bare `.a` is refused. The
  plugin's sources find its headers. Two plugins may bring the same framework: it is linked once, and a different one of the
  same name fails the build.
- **Dynamic or static** is read from the binary. A dynamic one is embedded (run path `@executable_path/Frameworks`) and marked
  to be signed with the app, which simulator builds are not. A static one is linked with `-ObjC`, since such SDKs add categories,
  and with Swift's library folders; the `.bundle` folders in it go into the app. Its privacy manifest does not: a store release
  needs it in the app's own.
- **`systemFrameworks`:** Apple's, by name (`StoreKit`). No CocoaPods, no Swift packages.
- **`resources`:** files or `.bundle` folders of the plugin's folder, into the app's bundle. Two of one name fail the build, and
  so does a name of the app's own (`game.n2pack`, `Info.plist`, `Assets.car`).
- **The lock of added plugins** compares only files that came with the plugin, so a framework put into the folder is no change;
  a test keeps it so. `plugins remove` still wants `--force` before it deletes one.
- **A remote build** (GitHub Actions) has only what is committed. A framework that git does not track fails before the build is
  sent, unless the game's workflow sets `N2BUILD_FRAMEWORK_DIRS` itself.
- **Pause:** any view controller presented over the game's pauses it, whatever its style: the display link goes on and asks for
  `presentedViewController` before each frame, since `viewDidDisappear` is not called for the styles that leave the game visible.
  "Covered" and "in the background" are two flags, and the game gets `Paused` and `Resumed` when either is set and when both are
  clear. An SDK that shows its own `UIWindow` instead is not noticed.
- **Test:** made-up SDKs compiled in CI, one dynamic and one static, as `.xcframework`. The plugin presents the SDK's view
  controller through `get_platform`; the simulator must log the id read back from `Info.plist`, a resource's text, the event, and
  that no frame ran while it was there. A framework that is missing fails with its `from`; one found in a named folder builds.
  The app's run paths are checked, and that a build without the plugin leaves nothing of it.

## Design: #614 on remote hosts

- **Flag** `--allow-plugin-changes`, off by default. Closed on a play host and a `--read-only` host. The admin role, and with
  `--build-owner` that user only (which may now also be given with this flag alone, and is always set when given). It opens nothing else: loading stays
  `--allow-plugins`, building `--allow-builds`. The answers carry all three, so the editor can say which one is missing.
- **Protocol 1.53.0**, two Admin commands and the capability `pluginStore`. `PluginStoreStart(action, name, version)` starts one
  run of the host's own n2build and answers at once; `GetPluginStore()` reads how it went. Actions: `installed`, `available`,
  `preview`, `add`, `remove`, and `cancel`. One run at a time.
- **The client sends a plugin's name and version and nothing else.** No address, commit, folder or flag: `add` is only for what
  the last `preview` of the same user showed, with that name and version, and the host itself passes n2build the commit and the
  folder of that preview (`--expect-commit`, `--expect-folder`). A name is `[A-Za-z0-9_-]`, 64 characters, so n2build takes it
  from the repository that the host's operator uses (`N2BUILD_PLUGIN_REPOSITORY`, else the official one).
- **A plugin that came from elsewhere is not updated:** a new n2build option `--same-source` refuses it, checked again when it
  is added. Removing is fine, but never with `--force`: changed files are for whoever has the machine.
- **Not beside a build:** a change is refused while a build runs or serves, and a build or Remote Play while a change runs.
- **`project.n2proj`:** the host holds the file in memory and writes it whole, so n2build leaves it alone
  (`--keep-project-file`) and the host puts the finished change into `build.plugins`, on its main thread, with or without a
  client.
- **Cut off halfway** (cancelled, the host stopped, a full disk): n2build writes down a change before the first file moves and
  recognises every file of both versions afterwards, so adding again or removing repairs it. Until then nothing builds with it.
- **Answers** carry no path of the host and no address that is not plain https.
- **Log:** one line for each change that was started and one for how it ended, with user, plugin, version and commit.
- **Review:** a subagent disagreed with the first version: an interrupted change could not be repaired remotely, a failed run
  could lose a project setting, `--build-owner` with the new flag alone would have let every admin in, answers could carry
  paths and private addresses, a version had no rule, and a slow add could not be cancelled. All six are adopted above. The review of
  the finished change found that a half-changed plugin was still built, and that two cut-offs in a row, or adding another
  plugin in between, lost what the repair needs; all fixed, with tests.

## Design: gamepads on phones (issue #606)

Found first: the iOS player reads no gamepad at all, and the Android player has one gamepad that is always "there", shared by
every device. Android's right stick and triggers can't have worked: GameActivity reports only the X and Y axes until the others
are asked for (`GameActivityPointerAxes_enableAxis`), and nothing asks. A D-pad that is a hat axis (most pads) is not read either.

- **`Input::DeviceGamepads`** (engine, no platform code, tested by `engine_tests`): which gamepad of the system holds which
  slot, with its state, name and identity. A gamepad takes the lowest free slot and keeps it until it goes; one that goes
  leaves nothing pressed. Both players use it.
- **Rumble** goes through the platform's `InputDevice` (`SetGamepadRumble(id, low, high)`, false by default): on Android and
  iOS `Rumble`'s output asks the window's device, so the gamepad that shakes is the one the slot is read from. Never the phone
  itself. When the app is paused every rumble stops, on every platform: nothing would stop a timed one while no frames run.
- **Android:** `InputDevice` through JNI from the game's thread, with framework classes only (no Java of ours, so an app that
  embeds the player has it too). Gamepads are looked up at the start, once a second and when an unknown device sends an event;
  a virtual device is none. The vendor id gives the type, else the name. Events go to their device's slot; D-pad key codes
  count as a gamepad's only when a gamepad sent them. Sticks X/Y and Z/RZ, triggers LTRIGGER/RTRIGGER or BRAKE/GAS, the hat as
  the D-pad. Rumble: from Android 12 the pad's `VibratorManager` (two motors: the first is the heavy one, as SDL takes it; one
  motor: the stronger of the two values), before that its `Vibrator`; a repeating waveform until it is stopped.
- **iOS:** `GCController` (GameController.framework): connect and disconnect notifications, state read once a frame from
  `extendedGamepad`; one without it (the Siri Remote) is none. The type comes from `productCategory`. Rumble through
  `GCDeviceHaptics` and Core Haptics: an engine for each handle, else one for the default place. Both frameworks are Apple's.
- **Connected and disconnected:** the documented way to poll stays (`Input.GetConnectedGamepads`); no new event.
- **Not checked by CI:** any real gamepad. The combined checklist has the steps. Android's part is checked with a gamepad that
  the emulator's `hid` command makes up.
- **Review:** a subagent agreed, with thirteen findings, all adopted. The ones that change behaviour: a fingerprint sensor that
  says it is a gamepad gets no slot; the Switch Pro Controller's trigger keys are read; iOS's Nintendo buttons are turned
  back to their places; before Android 12 a rumble is on or off; held buttons are let go when the app is paused; a rumble
  without a duration ends then and does not come back; the arrow keys of a remote control or keyboard are no longer a
  gamepad's D-pad on Android. The review of the finished change found six more points, fixed too: among them a light touch on
  a trigger that read as a full press, and an Android rumble that could become impossible to stop.

## Design decisions made during the work

- **A setting's targets are its `platforms`** (the design above first said `targets`): the word the manifest already uses for
  the plugin itself. `targets` there is an error, so that a slip is not a key every target needs. Reviewed with #631.
- **No setting may be called like a secret**, nor hold a PEM block: the editor refuses the same in `build.targets`. A plugin
  that is itself called so takes its settings from `build.pluginSettings` only. Reviewed with #631.

- **The host's functions** (the design above): a subagent disagreed with the first version (delivery in network modes, hosts
  that only edit, `struct_size` on 32-bit systems, C++ `Log` off the main thread, the owner of a callback, Android's game
  thread) and agreed with the revised one.
- **Android SDKs** (the design above): reviewed twice. The second review still disagreed on three points, which were all taken
  over: a `${key}` that is not set or not declared fails the build; a manifest inside an SDK sees a setting only when every
  plugin that has the key says the same; a plugin whose name makes no Java package needs `namespace`.
- **iOS SDKs** (the design above): a subagent disagreed with the first version, and all ten of its points were taken over. A
  static framework's privacy manifest is not carried into the app; the docs say so.
- **Adding plugins from the editor** (#614): a dry run, a dialog of the main process, and `--expect-commit` with
  `--expect-folder`, so that only what was shown is added. A plugin from another address than the project's is called a
  replacement. Both came out of the diff reviews.

- **OpenAL Soft in an iOS app** (found by the first full Apple run): it was loaded from the build folder. Choices: link it
  statically (its LGPL licence makes that awkward), carry the loose library (the App Store refuses one), or a framework in the
  app. Taken: the framework, called `OpenALSoft`, since Apple has an `OpenAL.framework`. Reviewed with #635.
- **The editor's ssh tunnel** (frontend #130): OpenSSH refuses local port 0, so the editor picks a free port and tries three
  times. The forward counts as up only after ssh's line that names that port and its line after the bind. Reviewed.

## Deferred

Nothing. No decision came up that the answers above do not cover.
