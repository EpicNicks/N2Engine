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

## Design decisions made during the work

- **A setting's targets are its `platforms`** (the design above first said `targets`): the word the manifest already uses for
  the plugin itself. `targets` there is an error, so that a slip is not a key every target needs. Reviewed with #631.
- **No setting may be called like a secret**, nor hold a PEM block: the editor refuses the same in `build.targets`. A plugin
  that is itself called so takes its settings from `build.pluginSettings` only. Reviewed with #631.

## Deferred
