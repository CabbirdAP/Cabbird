'use strict';

const fs = require('node:fs');
const path = require('node:path');
const Module = require('node:module');
const { TextDecoder } = require('node:util');

const COMBINED_ENGINE_ID = 'combined';

function ensureCombinedEngine(managerRoot, showWarnings = true) {
  const directory = path.join(managerRoot, 'engines', COMBINED_ENGINE_ID);
  if (fs.existsSync(path.join(directory, 'cabbird-engine.json'))) {
    const required = [
      'd3d11.dll', 'd3dx.ini',
      'Core/APMI/main.ini',
      'Core/APMIv1/main.ini', 'Core/APMIv1/Helpers.ini',
      'Core/APMIv1/API.ini', 'Core/APMIv1/MergedSkinning.ini',
      'Core/APMIv1/Shaders/MeshSkinner.hlsl', 'Core/APMIv1/Shaders/GatherSkinBones.hlsl',
      'Core/SSMT/Core.ini',
      'AzurLua/AzurLuaBootstrap.dll', 'AzurLua/AzurLuaHost.dll',
      'AzurLua/LICENSE', 'AzurLua/runtime/bootstrap.lua',
    ];
    return { directory, available: required.every(file => fs.existsSync(path.join(directory, file))) };
  }
  const canonical = path.join(managerRoot, 'engines', 'apmiv1');
  const loader = path.join(directory, 'd3d11.dll');
  const settings = path.join(directory, 'd3dx.ini');
  if (!fs.existsSync(path.join(canonical, 'd3d11.dll')) || !fs.existsSync(path.join(canonical, 'd3dx.ini'))) {
    return { directory, available: false };
  }
  fs.mkdirSync(directory, { recursive: true });
  if (!fs.existsSync(loader)) {
    fs.copyFileSync(path.join(canonical, 'd3d11.dll'), loader);
  }
  for (const file of ['d3dcompiler_47.dll']) {
    const source = path.join(canonical, file);
    const destination = path.join(directory, file);
    if (fs.existsSync(source) && !fs.existsSync(destination)) fs.copyFileSync(source, destination);
  }
  for (const name of ['AzurLua', 'prerequisites', 'ShaderCache', 'ShaderFixes']) {
    const source = path.join(canonical, name);
    const destination = path.join(directory, name);
    if (fs.existsSync(source) && !fs.existsSync(destination)) fs.cpSync(source, destination, { recursive: true });
  }
  const mergedConfig = `; Cabbird four-engine compatibility profile\n; One authoritative loader is used; the four original DLLs are not injected together.\n[Loader]\ntarget = AzurPromilia.exe\nmodule = d3d11.dll\nrequire_admin = true\ndelay = 3\n\n[Logging]\nshow_warnings = ${showWarnings ? 1 : 0}\nlog_level = warning\nunbuffered = 1\n\n[Constants]\nglobal $costume_mods = 1\n\n[Include]\ninclude = ..\\..\\resources\\bundle\\engine\\APMI\\main.ini\ninclude = ..\\apmiv1\\Core\\APMIv1\\main.ini\ninclude = ..\\ssmt-apmi\\Core\\Core.ini\ninclude_recursive = Mods\nexclude_recursive = DISABLED*\nexclude_recursive = desktop.ini\n`;
  if (!fs.existsSync(settings) || fs.readFileSync(settings, 'utf8') !== mergedConfig) {
    fs.writeFileSync(settings, mergedConfig, 'utf8');
  }
  return { directory, available: true };
}

function getEngineState(managerRoot) {
  const settingsFile = path.join(managerRoot, 'cabbird-engines.json');
  const settings = fs.existsSync(settingsFile)
    ? JSON.parse(fs.readFileSync(settingsFile, 'utf8')) : {};
  const showWarnings = settings.showWarnings !== false;
  const combined = ensureCombinedEngine(managerRoot, showWarnings);
  const engines = [
    { id: 'bundled', name: 'AzurModManager', engineDir: path.join(managerRoot, 'resources', 'bundle', 'engine') },
    { id: 'ssmt-apmi', name: 'SSMT APMI', engineDir: path.join(managerRoot, 'engines', 'ssmt-apmi') },
    { id: 'apmiv1', name: 'APMI v1', engineDir: path.join(managerRoot, 'engines', 'apmiv1') },
    { id: 'reshade-apmi', name: 'ReShade APMI', engineDir: path.join(managerRoot, 'engines', 'reshade-apmi') },
    { id: COMBINED_ENGINE_ID, name: 'Four-engine compatibility (single loader)', engineDir: combined.directory },
  ].map(engine => ({ ...engine, available: ['d3d11.dll', 'd3dx.ini'].every(
    name => fs.existsSync(path.join(engine.engineDir, name))) }));
  engines.find(engine => engine.id === COMBINED_ENGINE_ID).available = combined.available;
  const selectedEngine = settings.selectedEngine || 'bundled';
  if (!engines.some(engine => engine.id === selectedEngine)) throw new Error('Unknown selected MOD engine: ' + selectedEngine);
  const enabledEngines = Array.isArray(settings.enabledEngines) && settings.enabledEngines.length
    ? [...new Set(settings.enabledEngines.filter(id => engines.some(engine => engine.id === id)))]
    : selectedEngine === COMBINED_ENGINE_ID
      ? ['bundled', 'ssmt-apmi', 'apmiv1', 'reshade-apmi'] : [selectedEngine];
  return { engines, selectedEngine, enabledEngines, showWarnings };
}

function selectEngine(managerRoot, engineId) {
  const state = getEngineState(managerRoot);
  const engine = state.engines.find(engine => engine.id === engineId);
  if (!engine) throw new Error('Unknown MOD engine: ' + engineId);
  if (!engine.available) throw new Error('The selected MOD engine is not installed');
  applyWarningVisibility(engine.engineDir, state.showWarnings);
  fs.writeFileSync(path.join(managerRoot, 'cabbird-engines.json'), JSON.stringify({
    schemaVersion: 2,
    selectedEngine: engineId,
    enabledEngines: engineId === COMBINED_ENGINE_ID
      ? ['bundled', 'ssmt-apmi', 'apmiv1', 'reshade-apmi'] : [engineId],
    showWarnings: state.showWarnings,
  }, null, 2), 'utf8');
  return { engines: state.engines, selectedEngine: engineId, showWarnings: state.showWarnings,
    enabledEngines: engineId === COMBINED_ENGINE_ID
      ? ['bundled', 'ssmt-apmi', 'apmiv1', 'reshade-apmi'] : [engineId] };
}

function applyWarningVisibility(engineDir, showWarnings) {
  const filename = path.join(engineDir, 'd3dx.ini');
  const original = fs.readFileSync(filename, 'utf8');
  const newline = original.includes('\r\n') ? '\r\n' : '\n';
  const lines = original.split(/\r?\n/);
  let start = lines.findIndex(line => /^\s*\[Logging\]\s*(?:;.*)?$/i.test(line));
  if (start === -1) {
    if (lines.at(-1) === '') lines.pop();
    lines.push('', '[Logging]');
    start = lines.length - 1;
  }
  let end = start + 1;
  while (end < lines.length && !/^\s*\[/.test(lines[end])) ++end;
  const values = { show_warnings: showWarnings ? '1' : '0', log_level: 'warning', unbuffered: '1' };
  for (const [key, value] of Object.entries(values)) {
    const pattern = new RegExp('^\\s*' + key + '\\s*=', 'i');
    const index = lines.findIndex((line, index) => index > start && index < end && pattern.test(line));
    if (index === -1) { lines.splice(end++, 0, key + ' = ' + value); }
    else lines[index] = key + ' = ' + value;
  }
  const text = lines.join(newline);
  if (text !== original) fs.writeFileSync(filename, text, 'utf8');
}

function setEngineWarnings(managerRoot, showWarnings) {
  if (typeof showWarnings !== 'boolean') throw new Error('A boolean warning display value is required');
  const state = getEngineState(managerRoot);
  const engine = state.engines.find(entry => entry.id === state.selectedEngine);
  if (!engine?.available) throw new Error('The selected MOD engine is not installed');
  applyWarningVisibility(engine.engineDir, showWarnings);
  fs.writeFileSync(path.join(managerRoot, 'cabbird-engines.json'), JSON.stringify({
    schemaVersion: 2, selectedEngine: state.selectedEngine, enabledEngines: state.enabledEngines, showWarnings,
  }, null, 2), 'utf8');
  return { ...state, showWarnings };
}

function prepareLoaderConfiguration(engineDir) {
  const settings = path.join(engineDir, 'd3dx.ini');
  if (!fs.existsSync(settings)) return false;
  const original = fs.readFileSync(settings, 'utf8');
  let inLoader = false, changed = false;
  const text = original.split(/(?<=\n)/).filter(line => {
    const content = line.replace(/\r?\n$/, '');
    const section = /^\s*\[([^\]]+)\]/.exec(content);
    if (section) inLoader = section[1].trim().toLowerCase() === 'loader';
    // The launcher starts the game itself. A bare optional launch key is
    // rejected by the loader's INI parser, including on an F10 reload.
    if (inLoader && /^[ \t]*launch[ \t]*=[ \t]*$/i.test(content)) {
      changed = true;
      return false;
    }
    return true;
  }).join('');
  if (changed) fs.writeFileSync(settings, text, 'utf8');
  return changed;
}

function prepareEngineCompatibility(managerRoot, engineId, options = {}) {
  const state = getEngineState(managerRoot);
  const engine = state.engines.find(entry => entry.id === engineId);
  if (!engine || !engine.available) throw new Error('The selected MOD engine is not installed');
  applyWarningVisibility(engine.engineDir, state.showWarnings);
  const loaderConfigRepaired = prepareLoaderConfiguration(engine.engineDir);
  const loaderDll = path.join(engine.engineDir, 'd3d11.dll');
  const required = new Set();
  const repoDir = path.join(managerRoot, 'mods');
  const { decodeText, inspectDirectory, sourceMetadata } = require('./mod-usage.cjs');
  const walk = (directory, depth) => {
    if (depth > 20) throw new Error('The MOD directory is too deeply nested for engine compatibility inspection');
    for (const item of fs.readdirSync(directory, { withFileTypes: true })) {
      if (/^DISABLED/i.test(item.name) || item.isSymbolicLink()) continue;
      const filename = path.join(directory, item.name);
      if (item.isDirectory()) walk(filename, depth + 1);
      else if (item.isFile() && /\.ini$/i.test(item.name)) {
        const text = decodeText(fs.readFileSync(filename)).split(/\r?\n/)
          .filter(line => !/^\s*[;#]/.test(line)).join('\n');
        if (/^\s*\[Filter[^\]]*\]/im.test(text)) required.add('Filter');
        for (const token of ['srv_first_slot', 'srv_last_slot']) {
          if (new RegExp('\\b(?:ps|vs|cs|hs|ds|gs)->' + token + '\\b', 'i').test(text)) required.add(token);
        }
      }
    }
  };
  if (fs.existsSync(repoDir) && !fs.lstatSync(repoDir).isSymbolicLink()) {
    const engineRequirements = [];
    const engineName = id => state.engines.find(candidate => candidate.id === id)?.name || id;
    for (const item of fs.readdirSync(repoDir, { withFileTypes: true })) {
      if (!item.isDirectory() || /^DISABLED/i.test(item.name) || item.isSymbolicLink()) continue;
      const modDir = path.join(repoDir, item.name);
      let authorUsage;
      const sourceFile = path.join(modDir, '.cabbird-source.json');
      try {
        const sourceStat = fs.lstatSync(sourceFile);
        if (sourceStat.isFile() && !sourceStat.isSymbolicLink() && sourceStat.size <= 512 * 1024) {
          authorUsage = sourceMetadata(JSON.parse(fs.readFileSync(sourceFile, 'utf8'))).usage;
        }
      } catch { /* A missing or invalid sidecar does not invalidate a local MOD. */ }
      const usage = inspectDirectory(modDir, { authorUsage });
      if (engineId !== COMBINED_ENGINE_ID && engineId !== 'apmiv1' && usage.engineStatus === 'config' &&
          usage.engines.length === 1 && usage.engines[0] === 'apmiv1') {
        engineRequirements.push({ name: item.name, engine: 'apmiv1', source: 'config' });
      } else if (engineId !== COMBINED_ENGINE_ID && options.enforceAuthorEngines === true && usage.engineStatus === 'author' &&
          usage.engines.length === 1 && usage.engines[0] !== engineId) {
        engineRequirements.push({ name: item.name, engine: usage.engines[0], source: 'author' });
      }
    }
    if (engineRequirements.length === 1 && engineRequirements[0].source === 'config') {
      throw new Error('Enabled MOD requires the APMI v1 engine: ' + engineRequirements[0].name);
    }
    if (engineRequirements.length) {
      const details = engineRequirements.map(item => `${item.name} requires ${engineName(item.engine)}`);
      throw new Error('The installed MOD engines do not support the enabled MOD configuration: selected ' +
        engineName(engineId) + '; ' + details.join('; '));
    }
    walk(repoDir, 0);
  }
  const features = [...required];
  const result = { upgraded: false, loaderDll, features };
  if (loaderConfigRepaired) result.loaderConfigRepaired = true;
  if (!features.length) return result;
  // These exact parser tokens distinguish the installed 1.4.5 loader from the
  // older 1.2.2 profile copies that reject resource filters and slot iteration.
  const supports = bytes => features.every(token => bytes.includes(Buffer.from(token + '\0', 'utf16le')));
  if (supports(fs.readFileSync(loaderDll))) return result;
  const suppliedLoader = path.join(managerRoot, 'resources', 'bundle', 'engine', 'd3d11.dll');
  if (!fs.existsSync(suppliedLoader) || !supports(fs.readFileSync(suppliedLoader))) {
    throw new Error('The installed MOD engines do not support the enabled MOD configuration: ' + features.join(', '));
  }
  // Install the existing, unmodified loader library while preserving the chosen
  // profile's configuration and Core. The caller runs this before game startup.
  fs.copyFileSync(suppliedLoader, loaderDll);
  result.upgraded = true;
  return result;
}

function loadEngineProfile(managerRoot, lib, state = getEngineState(managerRoot)) {
  const engine = state.engines.find(engine => engine.id === state.selectedEngine);
  if (!engine) throw new Error('Unknown MOD engine profile');
  const filename = path.join(lib, 'core.js');
  const original = fs.readFileSync(filename, 'utf8');
  const engineFunction = /function engineDir\(\) \{\r?\n  return path\.join\(bundleDir\(\), 'engine'\);\r?\n\}/g;
  const matches = [...original.matchAll(engineFunction)];
  if (matches.length !== 1) throw new Error('This AzurModManager core does not support the engine profile adapter');
  const source = original.replace(engineFunction, found => found.replace(
    "return path.join(bundleDir(), 'engine');", 'return ' + JSON.stringify(engine.engineDir) + ';'));
  const routed = new Module(filename, module);
  routed.filename = filename;
  routed.paths = Module._nodeModulePaths(path.dirname(filename));
  const previous = require.cache[filename];
  require.cache[filename] = routed;
  try {
    routed._compile(source, filename);
    routed.loaded = true;
  } catch (error) {
    if (previous) require.cache[filename] = previous;
    else delete require.cache[filename];
    throw error;
  }
  const loaderDll = path.join(engine.engineDir, 'd3d11.dll');
  routed.exports.resolveLoaderDll = async () => loaderDll;
  return { core: routed.exports, engineDir: engine.engineDir, loaderDll, ...state };
}

async function installRequirements({ requirements, engineDir, repoDir, mods, core, log }) {
  const result = { imported: [], skipped: [], errors: [] };
  if (!Array.isArray(requirements) || requirements.some(id => typeof id !== 'string')) {
    result.errors.push({ error: 'MOD requirements must be an array of known requirement IDs' });
    return result;
  }
  const allowed = ['APMITTL', 'APMIStableTextures'];
  const unknown = requirements.find(id => !allowed.includes(id));
  if (unknown) {
    result.errors.push({ src: unknown, error: 'This MOD requirement needs manual installation' });
    return result;
  }
  for (const id of new Set(requirements)) {
    try {
      const source = path.join(engineDir, 'prerequisites', id);
      if (!fs.existsSync(source)) throw new Error('The selected engine has no bundled package for this requirement');
      const roots = mods.findModRoots(source);
      if (!roots.length) throw new Error('The bundled requirement has no recognized MOD package');
      for (const root of roots) {
        const name = path.basename(root);
        const sameName = mod => path.basename(mod.path).replace(/^DISABLED_/, '').toLowerCase() === name.toLowerCase();
        const current = (await core.scanMods()).filter(sameName);
        const existing = current.find(mod => mod.enabled !== false) || current[0];
        if (existing) {
          if (existing.enabled === false) {
            await core.setModEnabled(null, existing, true);
            const enabled = (await core.scanMods()).find(mod => sameName(mod) && mod.enabled !== false);
            if (!enabled) throw new Error('The existing requirement could not be enabled');
          }
          result.skipped.push({ name, reason: 'Required package is already installed and enabled', requirement: id });
          continue;
        }
        const imported = await mods.importFromPath(root, { repoDir, onDup: 'skip', log });
        result.imported.push(...imported.imported.map(mod => ({ ...mod, requirement: id })));
        result.skipped.push(...imported.skipped);
        result.errors.push(...imported.errors);
      }
    } catch (error) {
      result.errors.push({ src: id, error: error.message });
    }
  }
  return result;
}

function prepareDeployedFrameworks(engineDir) {
  const result = { rewritten: [], disabled: [] };
  if (prepareLoaderConfiguration(engineDir)) result.loaderConfigRepaired = true;
  const modsDir = path.join(engineDir, 'Mods');
  const settings = path.join(engineDir, 'd3dx.ini');
  if (!fs.existsSync(modsDir) || !fs.existsSync(settings) ||
      !/^\s*include_recursive\s*=\s*Mods\s*(?:;.*)?$/im.test(fs.readFileSync(settings, 'utf8'))) return result;
  const frameworkNames = new Set(['main.ini', 'api.ini', 'helpers.ini', 'mergedskinning.ini']);
  const namespaceIsApmi = text => /^\s*namespace\s*=\s*APMIv1\s*(?:;.*)?$/im.test(text);
  const entries = [];
  const walk = directory => {
    for (const item of fs.readdirSync(directory, { withFileTypes: true })) {
      if (/^DISABLED/i.test(item.name) || item.isSymbolicLink()) continue;
      const filename = path.join(directory, item.name);
      if (item.isDirectory()) walk(filename);
      else if (item.isFile() && frameworkNames.has(item.name.toLowerCase())) {
        const bytes = fs.readFileSync(filename);
        let text;
        try { text = new TextDecoder('utf-8', { fatal: true }).decode(bytes); } catch { continue; }
        if (namespaceIsApmi(text)) entries.push({ filename, text });
      }
    }
  };
  walk(modsDir);
  const byPath = new Map(entries.map(entry => [entry.filename.toLowerCase(), entry]));
  const settingsText = fs.readFileSync(settings, 'utf8');
  let inInclude = false;
  let coreMain;
  for (const line of settingsText.split(/\r?\n/)) {
    const section = /^\s*\[([^\]]+)\]/.exec(line);
    if (section) inInclude = /^Include/i.test(section[1].trim());
    if (!inInclude || /^\s*[;#]/.test(line)) continue;
    const include = /^\s*include\s*=\s*([^;]+?)\s*(?:;.*)?$/i.exec(line);
    if (!include) continue;
    const resolved = path.resolve(engineDir, include[1].trim());
    if (path.basename(resolved).toLowerCase() === 'main.ini' &&
        path.basename(path.dirname(resolved)).toLowerCase() === 'apmiv1' &&
        path.basename(path.dirname(path.dirname(resolved))).toLowerCase() === 'core') {
      coreMain = resolved;
      break;
    }
  }
  const coreIncluded = Boolean(coreMain && fs.existsSync(coreMain));
  const coreDir = coreIncluded ? path.dirname(coreMain) : path.join(engineDir, 'Core', 'APMIv1');
  // The selected engine Core adds duplicate-hash allowances to its own shader
  // entries. Those lines do not change the framework commands being deduplicated.
  const comparable = text => {
    let inInclude = false;
    return text.split(/\r?\n/).map(line => line.trim()).filter(line => {
      const section = /^\[([^\]]+)\]/.exec(line);
      if (section) inInclude = /^Include/i.test(section[1]);
      if (!line || /^[;#]/.test(line) || /^allow_duplicate_hash\s*=\s*true$/i.test(line)) return false;
      const include = inInclude && /^include\s*=\s*([^;]+?)\s*(?:;.*)?$/i.exec(line);
      // Earlier recursive deployments removed these exact same-directory
      // framework includes. Accept that transformation when deduplicating a
      // deployment against the canonical Core; custom includes still differ.
      return !include || !frameworkNames.has(include[1].toLowerCase());
    }).join('\n');
  };
  const disabled = new Set();
  if (coreIncluded) {
    for (const entry of entries) {
      const core = path.join(coreDir, path.basename(entry.filename));
      if (!fs.existsSync(core)) continue;
      const coreText = fs.readFileSync(core, 'utf8');
      if (!namespaceIsApmi(coreText) || comparable(coreText) !== comparable(entry.text)) {
        throw new Error('Bundled APMIv1 framework differs from the selected engine Core: ' +
          path.relative(modsDir, entry.filename));
      }
      disabled.add(entry.filename.toLowerCase());
    }
  }
  for (const entry of entries) {
    const relative = path.relative(engineDir, entry.filename);
    if (disabled.has(entry.filename.toLowerCase())) {
      const destination = entry.filename + '.cabbird-disabled';
      if (fs.existsSync(destination)) {
        const existingStat = fs.lstatSync(destination);
        const core = path.join(coreDir, path.basename(entry.filename));
        if (!existingStat.isFile() || existingStat.isSymbolicLink() || !fs.existsSync(core) ||
            comparable(fs.readFileSync(destination, 'utf8')) !== comparable(fs.readFileSync(core, 'utf8'))) {
          throw new Error('The framework deployment contains an existing disabled copy: ' + relative);
        }
        fs.unlinkSync(destination);
      }
      fs.renameSync(entry.filename, destination);
      result.disabled.push(relative);
      continue;
    }
    let inInclude = false, changed = false;
    const text = entry.text.split(/\r?\n/).filter(line => {
      const section = /^\s*\[([^\]]+)\]/.exec(line);
      if (section) inInclude = /^Include/i.test(section[1]);
      const include = inInclude && /^\s*include\s*=\s*([^;]+?)\s*(?:;.*)?$/.exec(line);
      if (!include || !frameworkNames.has(include[1].toLowerCase()) || /[\\/]/.test(include[1])) return true;
      const target = path.join(path.dirname(entry.filename), include[1]).toLowerCase();
      if (!byPath.has(target) || disabled.has(target)) return true;
      // include_recursive already reads this same-namespace framework file;
      // explicit inclusion parses its Pool sections a second time.
      changed = true;
      return false;
    }).join(entry.text.includes('\r\n') ? '\r\n' : '\n');
    if (changed) {
      fs.writeFileSync(entry.filename, text, 'utf8');
      result.rewritten.push(relative);
    }
  }
  return result;
}

module.exports = { getEngineState, selectEngine, setEngineWarnings, prepareEngineCompatibility, loadEngineProfile, installRequirements, prepareDeployedFrameworks };
