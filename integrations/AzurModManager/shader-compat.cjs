'use strict';

const fs = require('node:fs');
const path = require('node:path');

function readIni(filename) {
  const text = fs.readFileSync(filename, 'utf8');
  const namespace = /^\s*namespace\s*=\s*([^;\r\n]+)/im.exec(text)?.[1].trim() || '';
  const sections = [];
  const headings = [...text.matchAll(/^\s*\[([^\]\r\n]+)\][^\r\n]*(?:\r?\n|$)/gm)];
  for (let index = 0; index < headings.length; ++index) {
    const heading = headings[index];
    const end = index + 1 < headings.length ? headings[index + 1].index : text.length;
    const body = text.slice(heading.index + heading[0].length, end);
    const values = new Map();
    for (const raw of body.split(/\r?\n/)) {
      const line = raw.trim();
      if (!line || /^[;#]/.test(line)) continue;
      const value = /^([^=]+?)\s*=\s*(.*?)\s*(?:;.*)?$/.exec(line);
      if (value) values.set(value[1].trim().toLowerCase(), value[2]);
    }
    sections.push({ filename, namespace, name: heading[1], start: heading.index,
      bodyStart: heading.index + heading[0].length, end, body, values, additions: new Map() });
  }
  return { filename, text, sections };
}

function shaderHash(section) {
  const value = section.values.get('hash');
  return value && /^[0-9a-f]{1,16}$/i.test(value) ? value.replace(/^0+/, '').toLowerCase() || '0' : '';
}
function cooperative(section) {
  return /^(?:true|yes|on|1|overrule|2)$/i.test(section.additions.get('allow_duplicate_hash') || section.values.get('allow_duplicate_hash') || '');
}
function knownConditionalHook(section) {
  const ns = section.namespace.toLowerCase();
  if (!cooperative(section)) return false;
  if (ns === 'xiaoyuswitch' && /^ShaderOverrideOutfit_[0-9a-f]{16}$/i.test(section.name) &&
      section.name.slice('ShaderOverrideOutfit_'.length).replace(/^0+/, '').toLowerCase() === shaderHash(section) &&
      /\bif\s+ib\s*==/i.test(section.body) && /\bdraw_type\s*==\s*2/i.test(section.body)) return true;
  return ns === 'shalleedit19' && /^ShaderOverride_Sagoma_mod_[0-9a-f]+_[0-9a-f]+_VS[01]$/i.test(section.name) &&
    /\bif\s+DRAW_TYPE\s*==\s*2\s*&&\s*\(ib\s*==/i.test(section.body) &&
    /^\s*checktextureoverride\s*=\s*ib\s*$/im.test(section.body);
}
function mishaOutlineTag(section) {
  if (section.namespace !== 'APMITools_misha_v11' || section.name !== 'ShaderOverrideMishaOutlineVS' ||
      section.values.get('filter_index') !== '2' || !shaderHash(section)) return false;
  if (section.values.has('allow_duplicate_hash') && !cooperative(section)) return false;
  // This section only classifies the outline VS for the MOD's vs == 2 checks.
  // It does not replace the shader or issue draws, unlike arbitrary overrides.
  return section.body.split(/\r?\n/).every(raw => !raw.trim() || /^[;#]/.test(raw.trim()) ||
    /^\s*(?:hash|filter_index|allow_duplicate_hash)\s*=/i.test(raw));
}

function prepareShaderCompatibility(engineDir) {
  const result = { rewritten: [], shared: [], unresolved: [] };
  const settings = path.join(engineDir, 'd3dx.ini');
  if (!fs.existsSync(settings)) return result;
  const includes = fs.readFileSync(settings, 'utf8');
  if (!/^\s*include_recursive\s*=\s*Mods\s*(?:;.*)?$/im.test(includes)) return result;
  let inInclude = false, coreFile;
  for (const line of includes.split(/\r?\n/)) {
    const section = /^\s*\[([^\]]+)\]/.exec(line);
    if (section) inInclude = /^Include/i.test(section[1].trim());
    if (!inInclude) continue;
    const include = /^\s*include\s*=\s*([^;]+?)\s*(?:;.*)?$/i.exec(line);
    if (!include) continue;
    const resolved = path.resolve(engineDir, include[1].trim());
    if (path.basename(resolved).toLowerCase() === 'main.ini' &&
        path.basename(path.dirname(resolved)).toLowerCase() === 'apmiv1' &&
        path.basename(path.dirname(path.dirname(resolved))).toLowerCase() === 'core') {
      coreFile = resolved;
      break;
    }
  }
  if (!coreFile || !fs.existsSync(coreFile)) return result;
  const core = readIni(coreFile);
  if (!core.sections.some(section => section.namespace === 'APMIv1')) return result;
  const files = [core];
  const modsDir = path.join(engineDir, 'Mods');
  if (!fs.existsSync(modsDir)) return result;
  const walk = directory => {
    for (const item of fs.readdirSync(directory, { withFileTypes: true })) {
      if (/^DISABLED/i.test(item.name) || item.isSymbolicLink()) continue;
      const filename = path.join(directory, item.name);
      if (item.isDirectory()) walk(filename);
      else if (item.isFile() && /\.ini$/i.test(item.name)) files.push(readIni(filename));
    }
  };
  walk(modsDir);
  const groups = new Map();
  for (const file of files) for (const section of file.sections) {
    if (!/^ShaderOverride/i.test(section.name)) continue;
    const hash = shaderHash(section);
    if (hash) { if (!groups.has(hash)) groups.set(hash, []); groups.get(hash).push(section); }
  }
  const previousTags = new Map(core.sections.filter(section => section.namespace === 'APMIv1' &&
    /^ShaderOverridePreviousPositionVS\d+$/i.test(section.name) && section.values.has('filter_index'))
    .map(section => [shaderHash(section), section.values.get('filter_index')]));
  for (const [hash, group] of groups) {
    if (group.length < 2) continue;
    const tagSection = group.find(mishaOutlineTag);
    if (tagSection && group.some(section => section !== tagSection && knownConditionalHook(section))) {
      if (!cooperative(tagSection)) tagSection.additions.set('allow_duplicate_hash', 'true');
    }
    const tag = previousTags.get(hash) || tagSection?.values.get('filter_index');
    if (tag) {
      for (const section of group) {
        const current = section.values.get('filter_index');
        if (current !== undefined && current !== tag) {
          // Do not change the meaning of an explicitly classified third-party shader.
          throw new Error('Conflicting shared shader filter values: ' + path.relative(engineDir, section.filename) + ' [' + section.name + ']');
        }
        if (current === undefined && knownConditionalHook(section)) section.additions.set('filter_index', tag);
        else if (current === undefined) result.unresolved.push({ hash,
          section: section.namespace + '/' + section.name, reason: 'Unknown shared shader classification' });
      }
    }
    if (group.some(section => !cooperative(section))) result.unresolved.push({ hash,
      sections: group.map(section => section.namespace + '/' + section.name), reason: 'Shader hooks did not all opt into cooperation' });
    if (group.some(section => section.additions.size)) result.shared.push(hash);
  }
  // Only known compatible metadata is inserted. Original commands, resources,
  // conditions, priorities and the author package in the repository are unchanged.
  for (const file of files) {
    let text = file.text;
    const changed = file.sections.filter(section => section.additions.size);
    for (const section of [...changed].reverse()) {
      const newline = file.text.includes('\r\n') ? '\r\n' : '\n';
      const additions = [...section.additions].map(([name, value]) => name + ' = ' + value).join(newline) + newline;
      text = text.slice(0, section.bodyStart) + additions + text.slice(section.bodyStart);
    }
    if (changed.length) {
      fs.writeFileSync(file.filename, text, 'utf8');
      result.rewritten.push(path.relative(engineDir, file.filename));
    }
  }
  return result;
}

module.exports = { prepareShaderCompatibility };
