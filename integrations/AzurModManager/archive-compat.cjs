'use strict';

const fs = require('node:fs');
const path = require('node:path');
const { execFile } = require('node:child_process');

function findSevenZip() {
  const programFiles = process.env.ProgramFiles || 'C:\\Program Files';
  const programFilesX86 = process.env['ProgramFiles(x86)'] || 'C:\\Program Files (x86)';
  const candidates = [
    path.join(programFiles, '7-Zip', '7z.exe'),
    path.join(programFilesX86, '7-Zip', '7z.exe'),
    path.join(programFiles, 'NVIDIA Corporation', 'NVIDIA App', '7z.exe'),
    path.join(programFiles, 'Unity', 'Editor', 'Data', 'Tools', '7z.exe'),
  ];
  return candidates.find(candidate => fs.existsSync(candidate)) || null;
}

function run(executable, args) {
  return new Promise((resolve, reject) => {
    execFile(executable, args, { windowsHide: true, timeout: 300000,
      maxBuffer: 16 * 1024 * 1024, encoding: 'utf8' }, (error, stdout, stderr) => {
      if (error) reject(new Error(String(stderr || error.message).trim().slice(0, 500)));
      else resolve(stdout);
    });
  });
}

function validateListing(listing) {
  const entries = listing.trim().split(/\r?\n\r?\n/).filter(Boolean);
  if (!entries.length) throw new Error('The archive contains no files');
  for (const entry of entries) {
    const fields = Object.fromEntries(entry.split(/\r?\n/).map(line => {
      const split = line.indexOf(' = ');
      return split < 0 ? ['', ''] : [line.slice(0, split), line.slice(split + 3)];
    }));
    const name = fields.Path;
    if (!name || /^[\\/]|^[A-Za-z]:/.test(name) ||
        name.replaceAll('\\', '/').split('/').some(part => part === '..' || part.includes(':'))) {
      throw new Error('The archive contains a path outside its MOD folder');
    }
    if (fields['Symbolic Link'] || fields['Hard Link'] || /^l/.test(fields.Attributes || '')) {
      throw new Error('Archive links are not supported for MOD import');
    }
    if (fields.Encrypted === '+') throw new Error('Password-protected archives must be extracted by their owner before import');
  }
}

function installArchiveCompat(archive) {
  const sevenZip = findSevenZip();
  const extractArchive = archive.extractArchive;
  if (sevenZip) archive.tools().sevenZip = sevenZip;
  archive.extractArchive = async (file, destination) => {
    const suffix = path.extname(file);
    const extension = suffix.toLowerCase();
    if (!['.zip', '.rar', '.7z'].includes(extension)) throw new Error('Unsupported MOD archive format: ' + extension);
    // The vendor importer names each detected MOD after its directory. A flat
    // archive must not inherit its random amm-unzip staging-directory name.
    const archiveName = path.basename(file, suffix);
    const contentName = !archiveName || archiveName === '.' || archiveName === '..' ? 'MOD' : archiveName;
    const contentRoot = path.join(destination, contentName);
    if (!sevenZip) return extractArchive(file, contentRoot);
    const listing = await run(sevenZip, ['l', '-slt', '-ba', '-sccUTF-8', '-p-', '--', file]);
    validateListing(listing);
    fs.mkdirSync(contentRoot, { recursive: true });
    await run(sevenZip, ['x', '-y', '-sccUTF-8', '-p-', '-o' + contentRoot, '--', file]);
    return '7z';
  };
  return { sevenZip, extensions: archive.supportedExts() };
}

module.exports = { installArchiveCompat, validateListing, findSevenZip };
