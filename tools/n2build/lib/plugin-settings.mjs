// The settings a game gives its native plugins (docs/scripting-lua.html#native-plugins-settings): an ad SDK's application
// id, say, which is the game's and not the plugin's. A plugin declares the keys in n2plugin.json; the game sets them in
// project.n2proj, for every target or for one:
//
//   "build": {
//     "pluginSettings": { "<plugin>": { "<key>": "text" } },
//     "targets": { "<target>": { "pluginSettings": { "<plugin>": { "<key>": "text" } } } }
//   }
//
//   readSettingDeclarations  n2plugin.json's "settings", checked
//   pluginSettingValues      each plugin's values for a target (the target's own win), and what is wrong with them
//   packagedProject          project.n2proj as a package holds it: only the target's plugins are listed, and a game that sets
//                            any names its target there
import { withBuildKey } from './project-text.mjs';
import { BuildError } from './report.mjs';

export const MAX_PLUGIN_SETTINGS = 64;
export const MAX_SETTING_BYTES = 4096;
const KEY = /^[A-Za-z][A-Za-z0-9_]{0,63}$/;
// The words the editor refuses in a key of build.targets, because project files are shared and shipped (LooksLikeSecretKey in
// engine/src/io/BuildTargets.cpp; a test compares them). A plugin that asked for such a key could not be set up in the editor
export const SECRET_WORDS = ['password', 'passwd', 'passphrase', 'secret', 'token', 'privatekey', 'credential', 'apikey', 'storepass', 'keypass', 'certificatedata'];

const looksSecret = (name) => SECRET_WORDS.some((word) => name.toLowerCase().replace(/[_\-. ]/g, '').includes(word));
const isObject = (value) => value !== null && typeof value === 'object' && !Array.isArray(value);

/**
 * {key: {description, platforms, optional}} of a manifest. platforms: the targets that need the key (null: every one).
 * fail(why) throws
 */
export function readSettingDeclarations(settings, fail) {
  if (settings === undefined) return {};
  if (!isObject(settings)) fail('settings must be an object');
  const entries = Object.entries(settings);
  if (entries.length > MAX_PLUGIN_SETTINGS) fail(`settings: more than ${MAX_PLUGIN_SETTINGS} keys`);
  return Object.fromEntries(entries.map(([key, declared]) => {
    if (!KEY.test(key)) fail(`settings: ${JSON.stringify(key)} is no key (a letter, then letters, digits and '_', at most 64)`);
    if (looksSecret(key)) {
      fail(`settings.${key}: a key can't be called like a secret. Its value is in the project's files and in every copy of the game, so no secret may be a setting; give a public id another name`);
    }
    if (!isObject(declared)) fail(`settings.${key} must be an object`);
    if (Object.hasOwn(declared, 'targets')) fail(`settings.${key}.targets: the targets that need a setting are its platforms, as the plugin's own are`);
    const { description = '', platforms = null, optional = false } = declared;
    if (typeof description !== 'string') fail(`settings.${key}.description must be text`);
    if (platforms !== null && !(Array.isArray(platforms) && platforms.every((target) => typeof target === 'string' && /^[a-z0-9][a-z0-9-]*$/.test(target)))) {
      fail(`settings.${key}.platforms must be a list of targets, such as ["android", "ios"]`);
    }
    if (typeof optional !== 'boolean') fail(`settings.${key}.optional must be true or false`);
    return [key, { description, platforms, optional }];
  }));
}

/** A pluginSettings object of the project: {plugin: {key: text}}, by its place in the file */
function readValues(value, where) {
  if (value === undefined || value === null) return {};
  if (!isObject(value)) throw new BuildError(`${where} must be an object of plugins`);
  for (const [plugin, keys] of Object.entries(value)) {
    if (!isObject(keys)) throw new BuildError(`${where}.${plugin} must be an object of settings`);
    for (const [key, text] of Object.entries(keys)) {
      if (typeof text !== 'string') throw new BuildError(`${where}.${plugin}.${key} must be text, in quotes`);
      if (text.includes('\0') || Buffer.byteLength(text) > MAX_SETTING_BYTES) throw new BuildError(`${where}.${plugin}.${key} is longer than ${MAX_SETTING_BYTES} bytes or has a zero character in it`);
      if (text.includes('-----BEGIN')) throw new BuildError(`${where}.${plugin}.${key} holds a key or a certificate. A setting is in the project's files and in every copy of the game: put no secret there`);
    }
  }
  return value;
}

/**
 * The values each plugin gets on a target.
 * @param project project.n2proj, parsed
 * @param plugins {name, settings}[]: those built for the target, with their declarations
 * @param listed every name in build.plugins
 * @returns {{values: Record<string, Record<string, string>>, missing: string[], warnings: string[]}} missing: a sentence for
 *   each required key that has no value
 */
export function pluginSettingValues({ project, target, system = target, plugins, listed }) {
  const shared = readValues(project?.build?.pluginSettings, 'build.pluginSettings');
  const own = readValues(project?.build?.targets?.[target]?.pluginSettings, `build.targets.${target}.pluginSettings`);
  for (const name of Object.keys(own)) {
    // The editor reads build.targets and refuses such a name there, at any depth: it would refuse every edit of the targets
    if (looksSecret(name)) throw new BuildError(`build.targets.${target}.pluginSettings.${name}: a plugin called like a secret can't have settings under build.targets, where the editor refuses the name: set them in build.pluginSettings.${name}`);
  }
  const warnings = [];
  for (const [values, where] of [[shared, 'build.pluginSettings'], [own, `build.targets.${target}.pluginSettings`]]) {
    for (const name of Object.keys(values)) {
      if (!listed.includes(name)) warnings.push(`${where}.${name}: the project lists no plugin of that name (build.plugins), so nothing reads it`);
    }
  }
  const missing = [];
  const values = Object.create(null); // a plugin may be called __proto__
  for (const { name, settings } of plugins) {
    const sharedValues = Object.hasOwn(shared, name) ? shared[name] : {};
    const ownValues = Object.hasOwn(own, name) ? own[name] : {};
    for (const [from, where] of [[sharedValues, 'build.pluginSettings'], [ownValues, `build.targets.${target}.pluginSettings`]]) {
      for (const key of Object.keys(from)) {
        if (Object.hasOwn(settings, key)) continue;
        const known = Object.keys(settings);
        throw new BuildError(`${where}.${name}.${key}: the plugin '${name}' has no setting of that name (${known.length ? `it has ${known.join(', ')}` : 'it declares none'}; plugins/${name}/n2plugin.json: settings)`);
      }
    }
    values[name] = { ...sharedValues, ...ownValues };
    for (const [key, { description, platforms, optional }] of Object.entries(settings)) {
      const needed = !optional && (platforms === null || platforms.includes(target) || platforms.includes(system));
      if (!needed || Object.hasOwn(values[name], key)) continue;
      const forAll = `build.pluginSettings.${name}.${key}`;
      missing.push(`The plugin '${name}' needs the setting ${key}${description ? ` (${description})` : ''}: set `
        + (looksSecret(name) ? `${forAll} in project.n2proj` : `build.targets.${target}.pluginSettings.${name}.${key} in project.n2proj, or ${forAll} for every target`));
    }
  }
  return { values, missing, warnings };
}

/** Whether project.n2proj's build sets anything for a plugin, for any target */
export function setsPluginValues(build) {
  if (!isObject(build)) return false;
  const targets = isObject(build.targets) ? Object.values(build.targets) : [];
  return [build, ...targets].some((from) => isObject(from?.pluginSettings) && Object.keys(from.pluginSettings).length > 0);
}

/** Where a package says which target it is for. The engine reads that target's settings (Plugins::PluginSettingsTarget) */
export const PACKAGED_TARGET = 'packagedTarget';

/**
 * project.n2proj for a package of the target: build.plugins without the plugins that are not for it, and with
 * build.packagedTarget when the project sets anything for a plugin. Else as it is
 * @param data {Buffer} the file
 * @param plugins {string[]|null} the listed plugins that are for the target (supportedPlugins); null: all of them
 * @returns {Buffer}
 */
export function packagedProject(data, target, plugins = null) {
  let build;
  let text = data.toString('utf8');
  try {
    build = JSON.parse(text)?.build;
  } catch {
    return data; // the caller packs what it was given; a build has read the project before
  }
  if (!isObject(build)) return data;
  if (Object.hasOwn(build, PACKAGED_TARGET)) throw new BuildError(`project.n2proj: build.${PACKAGED_TARGET} is what a package gets from n2build: take it out`);
  const kept = plugins && Array.isArray(build.plugins) ? build.plugins.filter((name) => plugins.includes(name)) : build.plugins;
  const leavesOut = kept !== build.plugins && kept.length < build.plugins.length;
  const namesTarget = setsPluginValues(build);
  if (!leavesOut && !namesTarget) return data;
  try {
    if (leavesOut) text = withBuildKey(text, 'plugins', kept, 'the game would look for plugins that are not for its target');
    if (namesTarget) text = withBuildKey(text, PACKAGED_TARGET, target, 'the game would not know its target');
    return Buffer.from(text);
  } catch (error) {
    throw new BuildError(`project.n2proj: ${error.message}`);
  }
}
