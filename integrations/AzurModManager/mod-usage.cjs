'use strict';

// MOD files are input data. This module only reads text; it never loads a MOD's
// JavaScript/Lua, executes a config, or follows a directory link.
const fs = require('node:fs');
const path = require('node:path');
const { TextDecoder } = require('node:util');

const profiles = ['bundled', 'ssmt-apmi', 'apmiv1', 'reshade-apmi'];
const provenanceName = '.cabbird-source.json';
const textExtensions = new Set(['.ini', '.lua', '.json', '.toml', '.txt', '.md']);

function decodeText(bytes) {
  if (bytes[0] === 0xff && bytes[1] === 0xfe) return new TextDecoder('utf-16le').decode(bytes.subarray(2));
  if (bytes[0] === 0xfe && bytes[1] === 0xff) return new TextDecoder('utf-16be').decode(bytes.subarray(2));
  try { return new TextDecoder('utf-8', { fatal: true }).decode(bytes); }
  catch { return new TextDecoder('gb18030').decode(bytes); }
}

function cleanUsage(value = {}) {
  return {
    engines: Array.isArray(value.engines) ? [...new Set(value.engines.filter(id => profiles.includes(id)))] : [],
    engineStatus: ['author', 'config', 'unknown'].includes(value.engineStatus) ? value.engineStatus : 'unknown',
    engineEvidence: typeof value.engineEvidence === 'string' ? value.engineEvidence : '',
    hotkeys: Array.isArray(value.hotkeys) ? value.hotkeys.filter(item => item && typeof item.key === 'string')
      .map(item => ({ key: item.key, description: String(item.description || ''), source: String(item.source || '') })) : [],
    hotkeyStatus: ['verified', 'author', 'none', 'partial', 'unknown'].includes(value.hotkeyStatus) ? value.hotkeyStatus : 'unknown',
    filesInspected: value.filesInspected === true,
  };
}

const keyNames = {
  VK_RIGHT: 'Right', VK_LEFT: 'Left', VK_UP: 'Up', VK_DOWN: 'Down',
  VK_SPACE: 'Space', VK_RETURN: 'Enter', VK_ESCAPE: 'Esc', VK_TAB: 'Tab',
  VK_BACK: 'Backspace', VK_DELETE: 'Delete', VK_INSERT: 'Insert', VK_HOME: 'Home',
  VK_END: 'End', VK_PRIOR: 'PageUp', VK_NEXT: 'PageDown', VK_SHIFT: 'Shift',
  VK_CONTROL: 'Ctrl', VK_MENU: 'Alt', VK_LSHIFT: 'LeftShift', VK_RSHIFT: 'RightShift',
  VK_LCONTROL: 'LeftCtrl', VK_RCONTROL: 'RightCtrl', VK_LMENU: 'LeftAlt', VK_RMENU: 'RightAlt',
  VK_LBUTTON: 'Mouse1', VK_RBUTTON: 'Mouse2', VK_MBUTTON: 'Mouse3', VK_XBUTTON1: 'Mouse4', VK_XBUTTON2: 'Mouse5',
  VK_OEM_MINUS: '-', VK_OEM_PLUS: '=', VK_OEM_1: ';', VK_OEM_2: '/', VK_OEM_3: '`',
  VK_OEM_4: '[', VK_OEM_5: '\\', VK_OEM_6: ']', VK_OEM_7: "'", VK_OEM_COMMA: ',', VK_OEM_PERIOD: '.',
  VK_ADD: 'Numpad+', VK_SUBTRACT: 'Numpad-', VK_MULTIPLY: 'Numpad*', VK_DIVIDE: 'Numpad/', VK_DECIMAL: 'Numpad.',
};

function vkName(value) {
  const number = Number(value);
  if (!Number.isInteger(number) || number < 0 || number > 255) return String(value);
  if (number >= 0x30 && number <= 0x39 || number >= 0x41 && number <= 0x5a) return String.fromCharCode(number);
  if (number >= 0x70 && number <= 0x87) return 'F' + (number - 0x6f);
  if (number >= 0x60 && number <= 0x69) return 'Numpad' + (number - 0x60);
  const common = { 1: 'Mouse1', 2: 'Mouse2', 4: 'Mouse3', 8: 'Backspace', 9: 'Tab', 13: 'Enter',
    16: 'Shift', 17: 'Ctrl', 18: 'Alt', 27: 'Esc', 32: 'Space', 33: 'PageUp', 34: 'PageDown',
    35: 'End', 36: 'Home', 37: 'Left', 38: 'Up', 39: 'Right', 40: 'Down', 45: 'Insert', 46: 'Delete',
    186: ';', 187: '=', 188: ',', 189: '-', 190: '.', 191: '/', 192: '`', 219: '[', 220: '\\', 221: ']', 222: "'" };
  return common[number] || 'VK_0x' + number.toString(16).toUpperCase().padStart(2, '0');
}

function displayKey(value) {
  const raw = value.trim().replace(/^['"]|['"]$/g, '');
  let exact = false;
  const tokens = raw.split(/\s+/).filter(Boolean).map(token => {
    if (/^no_modifiers$/i.test(token)) { exact = true; return ''; }
    const upper = token.toUpperCase();
    if (/^NO_VK_/.test(upper)) return 'not ' + displayKey(upper.slice(3));
    if (/^NO_(?:CTRL|CONTROL|ALT|SHIFT)$/i.test(upper)) return 'not ' + displayKey(upper.slice(3));
    if (keyNames[upper]) return keyNames[upper];
    if (/^VK_[A-Z0-9]$/.test(upper)) return upper.slice(3);
    if (/^VK_F(?:[1-9]|1\d|2[0-4])$/.test(upper)) return upper.slice(3);
    if (/^VK_NUMPAD\d$/.test(upper)) return 'Numpad' + upper.slice(-1);
    if (/^(ctrl|control)$/i.test(token)) return 'Ctrl';
    if (/^shift$/i.test(token)) return 'Shift';
    if (/^alt$/i.test(token)) return 'Alt';
    return token;
  }).filter(Boolean);
  return tokens.join(' + ') + (exact ? ' (no modifiers)' : '');
}

function iniSections(text) {
  const sections = [];
  let current = { name: '', line: 1, values: [], comments: [], lines: [] };
  let pendingComments = [];
  for (const [index, line] of text.replace(/^\uFEFF/, '').split(/\r?\n/).entries()) {
    const trimmed = line.trim();
    if (/^[;#]/.test(trimmed)) { pendingComments.push(trimmed.replace(/^[;#]+\s*/, '')); continue; }
    const heading = /^\[([^\]]+)\]\s*(?:[;#].*)?$/.exec(trimmed);
    if (heading) {
      sections.push(current);
      current = { name: heading[1], line: index + 1, values: [], comments: pendingComments.slice(-2), lines: [] };
      pendingComments = [];
      continue;
    }
    if (!trimmed) { pendingComments = []; continue; }
    pendingComments = [];
    current.lines.push(trimmed.replace(/\s+;.*$/, '').trim());
    const assignment = /^([^=]+?)\s*=\s*(.*)$/.exec(trimmed);
    if (assignment) current.values.push({ name: assignment[1].trim().toLowerCase(),
      value: assignment[2].replace(/\s+;.*$/, '').trim(), line: index + 1 });
  }
  sections.push(current);
  return sections;
}

function stripLuaComments(text) {
  // Preserve line count for evidence. Long comments are blanked before line comments.
  return text.replace(/--\[(=*)\[[\s\S]*?\]\1\]/g, match => match.replace(/[^\r\n]/g, ' '))
    .split(/\r?\n/).map(line => {
      let quote = '', escaped = false;
      for (let i = 0; i < line.length; ++i) {
        const char = line[i];
        if (quote) {
          if (escaped) escaped = false;
          else if (char === '\\') escaped = true;
          else if (char === quote) quote = '';
        } else if (char === '"' || char === "'") quote = char;
        else if (char === '-' && line[i + 1] === '-') return line.slice(0, i);
      }
      return line;
    }).join('\n');
}

function disabledPath(filename) { return filename.split(/[\\/]/).some(part => /^disabled[_-]/i.test(part)); }

function inspectTextFiles(files, options = {}) {
  const author = cleanUsage(options.authorUsage);
  const result = cleanUsage();
  let recognized = 0, luaFiles = 0, partial = options.complete === false;
  let engineHint = '', sawAzurLua = false, sawMigoto = false;
  const add = (key, description, source) => {
    if (key && !result.hotkeys.some(item => item.key === key && item.description === description && item.source === source))
      result.hotkeys.push({ key, description, source });
  };
  for (const file of files) {
    if (!file || typeof file.text !== 'string' || typeof file.path !== 'string') { partial = true; continue; }
    if (!options.includeDisabled && disabledPath(file.path)) continue;
    const extension = path.extname(file.path).toLowerCase();
    const text = file.text;
    if (extension === '.ini') {
      const sections = iniSections(text);
      const active = sections.flatMap(section => section.lines).join('\n');
      const azurLua = /\bapi\s*=\s*azlua\d*\b/i.test(active);
      if (azurLua) sawAzurLua = true;
      if (/\\APMIv1\\/i.test(active) || /(?:include|run)\s*=.*APMIv1/i.test(active)) engineHint = 'apmiv1';
      else if (!engineHint && /\\APMI\\|\\APMIStableTextures(?:V\d+)?\\/i.test(active)) engineHint = 'ssmt-apmi';
      const migoto = sections.some(section => /^(?:TextureOverride|ShaderOverride|ShaderRegex|CustomShader|Present$|Key|CommandList|Resource)/i.test(section.name));
      if (migoto) { sawMigoto = true; ++recognized; }
      for (const section of sections) {
        if (!/^Key/i.test(section.name)) continue;
        const bindings = section.values.filter(value => value.name === 'key' || value.name === 'back');
        if (!bindings.length) continue;
        const condition = section.values.find(value => value.name === 'condition')?.value;
        const type = section.values.find(value => value.name === 'type')?.value;
        const values = section.values.filter(value => /^\$/.test(value.name)).map(value => `${value.name}=${value.value}`).join(', ');
        for (const binding of bindings) {
          const label = section.name.replace(/^Key[_\s-]*/i, '') || section.name;
          const description = [label, binding.name === 'back' ? 'reverse cycle' : '', type,
            condition ? 'if ' + condition : '', values].filter(Boolean).join(' | ');
          add(displayKey(binding.value), description, `${file.path}:${binding.line}`);
        }
      }
    } else if (extension === '.lua') {
      ++luaFiles;
      sawAzurLua = true;
      const keysBeforeFile = result.hotkeys.length;
      const code = stripLuaComments(text);
      const constants = new Map();
      const settingDefaults = new Set();
      for (const match of code.matchAll(/\b(?:local\s+)?([A-Za-z_]\w*)\s*=\s*(0x[\da-f]+|\d+)\b/gi)) constants.set(match[1], match[2]);
      for (const match of code.matchAll(/\b(?:local\s+)?([A-Za-z_]\w*)\s*=\s*(?:ctx\.)?setting\s*\(\s*['"][^'"]+['"]\s*,\s*(0x[\da-f]+|\d+)\s*\)/gi)) {
        constants.set(match[1], match[2]);
        settingDefaults.add(match[1]);
      }
      const addLuaInput = (key, expression, source) => {
        const modifier = /^(?:(?:Left|Right)?(?:Ctrl|Alt|Shift))$/.test(key);
        const mouse = /^Mouse[1-5]$/.test(key);
        const detail = settingDefaults.has(expression) ? expression + ' (default)' : 'Lua input';
        add(key, modifier ? 'Lua modifier condition; not an independent switch key' :
          mouse ? 'Lua input component (mouse button); action depends on MOD logic' : detail, source);
        if (modifier || mouse) partial = true;
      };
      const input = /\b(?:key_down|key_pressed|is_key_down|is_key_pressed|GetAsyncKeyState|GetKeyDown|GetKeyUp|IsKeyDown|IsKeyPressed)\s*\(\s*([^,)]+)[^)]*\)/g;
      for (const match of code.matchAll(input)) {
        const expression = match[1].trim();
        const literal = /^(?:0x[\da-f]+|\d+)$/i.test(expression) ? expression : constants.get(expression);
        const quoted = /^['"]([A-Za-z0-9_]+)['"]$/.exec(expression);
        const line = code.slice(0, match.index).split('\n').length;
        if (literal !== undefined) addLuaInput(vkName(literal), expression, `${file.path}:${line}`);
        else if (quoted) addLuaInput(displayKey(quoted[1]), expression, `${file.path}:${line}`);
        else partial = true;
      }
      const unityMouse = /\b([A-Za-z_]\w*)\s*=\s*[A-Za-z_]\w*\.InputSystem\.Mouse\.current\b/g;
      const unityKeyboard = /\b([A-Za-z_]\w*)\s*=\s*[A-Za-z_]\w*\.InputSystem\.Keyboard\.current\b/g;
      for (const [pattern, kind] of [[unityMouse, 'Mouse'], [unityKeyboard, 'Keyboard']]) {
        for (const alias of code.matchAll(pattern)) {
          const escaped = alias[1].replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
          const properties = new RegExp('\\b' + escaped + '\\.([A-Za-z_]\\w*)\\.(?:isPressed|wasPressedThisFrame|wasReleasedThisFrame)\\b', 'g');
          for (const match of code.matchAll(properties)) {
            const name = match[1];
            const mouse = { leftButton: 'Mouse1', rightButton: 'Mouse2', middleButton: 'Mouse3', forwardButton: 'Mouse5', backButton: 'Mouse4' };
            const keyboard = { leftShiftKey: 'LeftShift', rightShiftKey: 'RightShift', leftCtrlKey: 'LeftCtrl', rightCtrlKey: 'RightCtrl',
              leftAltKey: 'LeftAlt', rightAltKey: 'RightAlt', spaceKey: 'Space', enterKey: 'Enter', escapeKey: 'Esc', tabKey: 'Tab',
              upArrowKey: 'Up', downArrowKey: 'Down', leftArrowKey: 'Left', rightArrowKey: 'Right' };
            const key = kind === 'Mouse' ? mouse[name] : keyboard[name] ||
              (/^[a-z]Key$/.test(name) ? name[0].toUpperCase() : /^f(?:[1-9]|1\d|2[0-4])Key$/.test(name) ? name.slice(0, -3).toUpperCase() : '');
            if (key) add(key, /(?:Ctrl|Alt|Shift)/.test(key) ? 'Unity InputSystem modifier condition: ' + name :
              'Unity InputSystem input component: ' + name, `${file.path}:${code.slice(0, match.index).split('\n').length}`);
            // A property read establishes an input component, not which other
            // inputs or hit-test conditions are required for its action.
            partial = true;
          }
        }
      }
      // Lua can register callbacks or calculate bindings outside the static calls
      // understood above. Never claim it has no keys from an empty regex result.
      if (result.hotkeys.length === keysBeforeFile) partial = true;
    }
  }
  result.filesInspected = options.complete !== false;
  if (author.engines.length) {
    result.engines = author.engines;
    result.engineStatus = author.engineStatus;
    result.engineEvidence = author.engineEvidence;
  } else if (engineHint) {
    result.engines = [engineHint];
    result.engineStatus = 'config';
    result.engineEvidence = engineHint === 'apmiv1' ? 'APMIv1 namespace referenced by MOD configuration' : 'APMI framework namespace referenced by MOD configuration';
  } else if (sawAzurLua || sawMigoto) {
    result.engines = [...profiles];
    result.engineStatus = 'config';
    result.engineEvidence = sawAzurLua ? 'AzurLua package; AzurLua bootstrap is included in each listed engine' : '3DMigoto INI package; no engine-specific namespace requirement found';
  }
  if (result.hotkeys.length) result.hotkeyStatus = partial ? 'partial' : 'verified';
  else if (recognized && !luaFiles && !partial) result.hotkeyStatus = 'none';
  else result.hotkeyStatus = 'unknown';
  if (!result.hotkeys.length && result.hotkeyStatus === 'unknown' && author.hotkeys.length) {
    result.hotkeys = author.hotkeys;
    result.hotkeyStatus = 'author';
  }
  return result;
}

function readFiles(root, includeDisabled) {
  const files = [];
  let complete = true, count = 0, bytes = 0;
  const rootPath = path.resolve(root);
  const walk = (directory, depth) => {
    if (depth > 20) { complete = false; return; }
    for (const item of fs.readdirSync(directory, { withFileTypes: true })) {
      if (++count > 10000) { complete = false; return; }
      const file = path.join(directory, item.name);
      const relative = path.relative(rootPath, file);
      if (!includeDisabled && disabledPath(relative)) continue;
      if (item.isSymbolicLink()) { complete = false; continue; }
      if (item.isDirectory()) walk(file, depth + 1);
      else if (item.isFile() && item.name !== provenanceName && textExtensions.has(path.extname(item.name).toLowerCase())) {
        try {
          const stat = fs.lstatSync(file);
          if (stat.size > 4 * 1024 * 1024 || bytes + stat.size > 32 * 1024 * 1024) { complete = false; continue; }
          bytes += stat.size;
          files.push({ path: relative.replaceAll('\\', '/'), text: decodeText(fs.readFileSync(file)) });
        } catch { complete = false; }
      }
    }
  };
  try {
    if (fs.lstatSync(rootPath).isSymbolicLink()) return { files, complete: false };
    walk(rootPath, 0);
  } catch { complete = false; }
  return { files, complete };
}

function inspectDirectory(root, options = {}) {
  const read = readFiles(root, options.includeDisabled === true);
  return inspectTextFiles(read.files, { ...options, complete: read.complete });
}

function sourceMetadata(source) {
  if (!source || !Number.isSafeInteger(source.modId) || source.modId <= 0 ||
      !Number.isSafeInteger(source.fileId) || source.fileId <= 0 ||
      source.pageUrl !== 'https://gamebanana.com/mods/' + source.modId) throw new Error('Invalid GameBanana MOD source metadata');
  return { schemaVersion: 1, modId: source.modId, fileId: source.fileId, pageUrl: source.pageUrl, usage: cleanUsage(source.usage),
    ...Object.fromEntries(['name', 'fileName', 'displayName'].filter(key => typeof source[key] === 'string' && source[key].trim())
      .map(key => [key, source[key]])) };
}

function inside(root, candidate) {
  const relative = path.relative(path.resolve(root), path.resolve(candidate));
  return relative !== '' && !relative.startsWith('..' + path.sep) && relative !== '..' && !path.isAbsolute(relative);
}

function saveImportSource(imported, source, repoDir) {
  const metadata = sourceMetadata(source);
  const repository = fs.realpathSync(repoDir);
  for (const mod of imported) {
    if (!mod || typeof mod.path !== 'string' || !inside(repoDir, mod.path) || fs.lstatSync(mod.path).isSymbolicLink() ||
        !inside(repository, fs.realpathSync(mod.path)))
      throw new Error('Imported MOD source path is outside the repository');
    const destination = path.join(mod.path, provenanceName);
    if (fs.existsSync(destination) && (fs.lstatSync(destination).isSymbolicLink() || fs.lstatSync(destination).nlink > 1))
      throw new Error('Imported MOD source metadata is a filesystem link');
    const identity = { ...metadata };
    if (metadata.name) identity.displayName = imported.length === 1 ? metadata.name : metadata.name + ' — ' + mod.name;
    fs.writeFileSync(destination, JSON.stringify(identity, null, 2), 'utf8');
  }
}

function enrichMods(mods, options = {}) {
  let names;
  try {
    const registry = JSON.parse(fs.readFileSync(options.registryPath || path.join(__dirname, 'mod-usage-data.json'), 'utf8'));
    if (registry.gameId === 26516) names = registry.mods;
  } catch { /* Local imports work without online catalog metadata. */ }
  return mods.map(mod => {
    let source;
    try {
      const file = path.join(mod.path, provenanceName);
      if (!fs.lstatSync(mod.path).isSymbolicLink() && fs.existsSync(file) && !fs.lstatSync(file).isSymbolicLink() &&
          fs.statSync(file).size <= 512 * 1024) source = sourceMetadata(JSON.parse(fs.readFileSync(file, 'utf8')));
    } catch { /* A missing or edited sidecar does not invalidate the MOD itself. */ }
    const usage = inspectDirectory(mod.path, { authorUsage: source?.usage });
    let name = source?.displayName || mod.name;
    if (/^(?:DISABLED[_-])?amm-unzip-\d+-[a-z0-9]+(?: \(\d+\))?$/i.test(name)) {
      const record = source && names?.[source.modId];
      if (source?.name) name = source.name;
      else if (record?.files?.[source.fileId] && typeof record.name === 'string' && record.name.trim()) name = record.name;
      else if (source?.fileName) name = path.parse(source.fileName).name;
    }
    return { ...mod, name, usage, ...(source ? { source: { modId: source.modId, fileId: source.fileId, pageUrl: source.pageUrl } } : {}) };
  });
}

module.exports = { inspectDirectory, inspectTextFiles, decodeText, displayKey, vkName, cleanUsage, saveImportSource, enrichMods, sourceMetadata };
