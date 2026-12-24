'use strict';

// Run with the manager's Electron executable and ELECTRON_RUN_AS_NODE=1.
// The GUI and this worker share the same repository, engine and settings.
const fs = require('node:fs');
const path = require('node:path');

async function launchWithCabbirdDependencies({ core, w32, gameDir, loaderDll, dependencies, onProgress }) {
  if (dependencies === undefined) dependencies = [];
  if (!Array.isArray(dependencies) || dependencies.some(file => typeof file !== 'string' ||
      !path.isAbsolute(file) || path.extname(file).toLowerCase() !== '.dll')) {
    throw new Error('Cabbird dependencies must be absolute DLL paths');
  }
  const key = file => path.normalize(file).replace(/^\\\\\?\\/, '').toLowerCase();
  const required = new Map(dependencies.map(file => [key(file), file]));
  for (const file of required.values()) {
    if (!fs.statSync(file).isFile()) throw new Error('Cabbird dependency is not a file: ' + file);
  }
  const confirmed = new Map();
  const failures = new Map();
  const injectDll = w32.injectDll;
  if (required.size) {
    // The distributed injector reports a truncated thread exit code as its DLL
    // base. Confirm the real module path while the game's main thread is still
    // suspended, before its extra-DLL error handling resumes the game.
    w32.injectDll = (pid, file) => {
      const expected = required.get(key(file));
      try {
        const result = injectDll(pid, file);
        if (expected) {
          if (!w32.listModules(pid).some(module => key(module) === key(expected))) {
            throw new Error('Cabbird dependency was not loaded before game startup: ' + expected);
          }
          if (!confirmed.has(pid)) confirmed.set(pid, new Set());
          confirmed.get(pid).add(key(expected));
          onProgress('Cabbird dependency ready: ' + expected + ' (PID ' + pid + ')');
        }
        return result;
      } catch (error) {
        if (expected) failures.set(pid, error.message);
        throw error;
      }
    };
  }
  let result;
  try {
    result = await core.launchGameInjected(gameDir, { mainDll: loaderDll, onProgress,
      ...(required.size ? { extraDlls: [...required.values()], verifyMs: 0 } : {}) });
  } finally {
    if (required.size) w32.injectDll = injectDll;
  }
  return { result, verify(pid) {
    const missing = [...required].find(([file]) => !confirmed.get(pid)?.has(file));
    if (missing) throw new Error(failures.get(pid) ||
      'Cabbird dependency preload was not confirmed for the selected game: ' + missing[1]);
  } };
}

async function reloadGame({ core, lib, gameDir, request, luaChanged, explicit, onProgress }) {
  const status = (state, detail, extra = {}) => ({ state, detail, confirmed: false,
    restartRequired: state === 'restart-required' || state === 'failed', ...extra });
  try {
    if (!gameDir) return status('restart-required', 'Select the game directory before reloading MODs');
    const w32 = require(path.join(lib, 'win32.js'));
    const regions = require(path.join(lib, 'regions.js'));
    const running = regions.GAME_PROCESS_NAMES.flatMap(name => w32.findProcesses(name));
    if (!running.length) return status('not-running', 'MODs are deployed and will load on the next MOD launch');
    const samePath = (left, right) => path.resolve(left).replace(/^\\\\\?\\/, '').toLowerCase() ===
      path.resolve(right).replace(/^\\\\\?\\/, '').toLowerCase();
    const loader = await core.resolveLoaderDll();
    const expectedGames = regions.GAME_EXE_NAMES.map(name => path.join(gameDir, name));
    const selected = running.filter(game => !request.pid || game.pid === request.pid).filter(game => {
      const modules = w32.listModules(game.pid);
      return modules.some(module => samePath(module, loader)) &&
        modules.some(module => expectedGames.some(executable => samePath(module, executable)));
    });
    if (selected.length !== 1) return status('restart-required',
      'The selected game and this MOD loader could not be verified; restart with Cabbird + MOD to load the imported MODs');
    const game = selected[0];
    if (!w32.listWindows().some(window => window.pid === game.pid)) return status('failed',
      'The verified MOD game has no target window; return to the game and retry', { pid: game.pid });
    const requiresLuaRestart = luaChanged || (explicit && (await core.scanMods()).some(
      mod => mod.enabled !== false && (mod.type === 'azurlua' || mod.api === 'azlua1')));
    const getForegroundWindow = w32.koffi.load('user32.dll').func('void * __stdcall GetForegroundWindow()');
    const findProcesses = w32.findProcesses;
    const sendCombo = w32.sendCombo;
    // The distributed helper otherwise picks the first same-named game and sends
    // global keyboard input even if focusing failed. Restrict both boundaries to
    // the executable + loader paths verified above.
    w32.findProcesses = name => findProcesses(name).filter(candidate => candidate.pid === game.pid);
    w32.sendCombo = (key, modifiers) => w32.isAlive(game.pid) &&
      w32.processIdOfWindow(getForegroundWindow()) === game.pid && sendCombo(key, modifiers);
    let result;
    try {
      result = await require(path.join(lib, 'reload.js')).reloadMods({ engineDir: core.engineDir(), onProgress });
    } finally {
      w32.findProcesses = findProcesses;
      w32.sendCombo = sendCombo;
    }
    if (!result.ok) return status('failed', result.detail || 'MOD reload input could not be sent', { pid: game.pid });
    return status('sent', requiresLuaRestart
      ? '3DMigoto reload requested; AzurLua changes require restarting the game'
      : 'MOD reload requested; return to the game to check the result',
      { pid: game.pid, key: result.key, restartRequired: requiresLuaRestart });
  } catch (error) {
    return status('failed', error.message);
  }
}

async function main() {
  const [action, gameDir, resultPath, cancelPath, requestPath] = process.argv.slice(2);
  if (!['configure', 'inspect', 'launch', 'scan', 'toggle', 'import', 'deploy', 'reload', 'select-engine', 'set-warnings'].includes(action) || !resultPath ||
      (['configure', 'inspect', 'launch'].includes(action) && !gameDir)) {
    throw new Error('Usage: cabbird-bridge.cjs <action> <game directory> <result file> [cancel file] [request file]');
  }
  const log = [];
  let engineInfo = {};
  const write = value => fs.writeFileSync(resultPath, JSON.stringify({ ...engineInfo, ...value }), 'utf8');
  const throwIfCancelled = () => {
    if (cancelPath && fs.existsSync(cancelPath)) throw new Error('MOD launch cancelled');
  };
  try {
    throwIfCancelled();
    const resources = path.join(__dirname, 'resources');
    const lib = path.join(resources, 'app.asar.unpacked', 'lib');
    const profileAdapter = require(path.join(__dirname, 'engine-profiles.cjs'));
    engineInfo = profileAdapter.getEngineState(__dirname);
    const request = requestPath ? JSON.parse(fs.readFileSync(requestPath, 'utf8')) : {};
    if (action === 'select-engine' || action === 'set-warnings') {
      const w32 = require(path.join(lib, 'win32.js'));
      const regions = require(path.join(lib, 'regions.js'));
      if (regions.GAME_PROCESS_NAMES.some(name => w32.findProcesses(name).length)) {
        throw new Error('Close the game before changing the MOD engine');
      }
      engineInfo = action === 'set-warnings'
        ? profileAdapter.setEngineWarnings(__dirname, request.showWarnings)
        : profileAdapter.selectEngine(__dirname, request.engineId);
    }
    if (['launch', 'select-engine'].includes(action) && typeof profileAdapter.prepareEngineCompatibility === 'function') {
      let compatible;
      const compatibilityOptions = { enforceAuthorEngines: action === 'launch' };
      try {
        compatible = profileAdapter.prepareEngineCompatibility(__dirname, engineInfo.selectedEngine, compatibilityOptions);
      } catch (error) {
        const apmiV1 = engineInfo.engines?.find(engine => engine.id === 'apmiv1' && engine.available);
        if (action !== 'launch' || !apmiV1 || !/^Enabled MOD requires the APMI v1 engine: /.test(error.message)) throw error;
        engineInfo = profileAdapter.selectEngine(__dirname, 'apmiv1');
        compatible = profileAdapter.prepareEngineCompatibility(__dirname, engineInfo.selectedEngine, compatibilityOptions);
        log.push('Selected APMI v1 because an enabled MOD requires it');
      }
      if (compatible.upgraded) log.push('Updated MOD engine for active configuration: ' + engineInfo.selectedEngine);
    }
    const { core, loaderDll, engineDir } = profileAdapter.loadEngineProfile(__dirname, lib, engineInfo);
    if (action === 'configure') {
      const state = await core.loadState();
      state.gameDir = gameDir;
      await core.saveState(state);
      write({ ok: true });
      return;
    }
    const mods = require(path.join(lib, 'mods.js'));
    const repoDir = path.join(__dirname, 'mods');
    const deployRepo = mods.deployRepo;
    // defaultRepoDir's development fallback points inside app.asar.unpacked when
    // Electron runs as Node. Supply the packaged GUI's actual repository instead.
    const prepareFrameworks = () => {
      if (typeof profileAdapter.prepareDeployedFrameworks !== 'function') return;
      const prepared = profileAdapter.prepareDeployedFrameworks(engineDir);
      for (const file of [...prepared.rewritten, ...prepared.disabled]) log.push('Prepared shared framework: ' + file);
      const shared = require(path.join(__dirname, 'shader-compat.cjs')).prepareShaderCompatibility(engineDir);
      if (shared.unresolved.length) {
        throw new Error('Unresolved shared shader conflicts: ' + [...new Set(shared.unresolved.map(item => item.hash))].join(', '));
      }
      for (const file of shared.rewritten) log.push('Prepared shared shader metadata: ' + file);
    };
    mods.deployRepo = async options => {
      const deployed = await deployRepo({ ...options, repoDir });
      try { prepareFrameworks(); }
      catch (error) { deployed.errors.push({ error: error.message }); }
      return deployed;
    };
    mods.defaultRepoDir = () => repoDir;
    const onProgress = line => log.push(line);
    if (['scan', 'toggle', 'import', 'deploy', 'reload', 'select-engine', 'set-warnings'].includes(action)) {
      const usage = require(path.join(__dirname, 'mod-usage.cjs'));
      const operation = { errors: [] };
      let luaChanged = false;
      if (action === 'toggle') {
        if (typeof request.path !== 'string' || typeof request.enabled !== 'boolean') {
          throw new Error('A MOD path and boolean enabled value are required');
        }
        const current = await core.scanMods();
        const selected = current.find(mod => mod.path === request.path);
        if (!selected) throw new Error('The selected MOD no longer exists in the repository');
        luaChanged = selected.type === 'azurlua' || selected.api === 'azlua1';
        await core.setModEnabled(null, selected, request.enabled);
      } else if (action === 'import') {
        if (!Array.isArray(request.paths) || request.paths.some(source => typeof source !== 'string' || !source)) {
          throw new Error('A list of MOD files or folders is required');
        }
        require(path.join(__dirname, 'archive-compat.cjs')).installArchiveCompat(require(path.join(lib, 'archive.js')));
        operation.imported = [];
        operation.skipped = [];
        if (request.requirements !== undefined) {
          const required = await profileAdapter.installRequirements({ requirements: request.requirements,
            engineDir, repoDir, mods, core, log: onProgress });
          operation.imported.push(...required.imported);
          operation.skipped.push(...required.skipped);
          operation.errors.push(...required.errors);
        }
        // A declared prerequisite must be available before importing the main
        // package. Already installed prerequisites remain visible on failure.
        for (const source of operation.errors.length ? [] : request.paths) {
          throwIfCancelled();
          try {
            const imported = await mods.importFromPath(source, { repoDir, onDup: 'rename', log: onProgress });
            operation.imported.push(...imported.imported);
            if (request.source !== undefined) usage.saveImportSource(imported.imported, request.source, repoDir);
            luaChanged ||= imported.imported.some(mod => mod.kind === 'azlua');
            operation.skipped.push(...imported.skipped);
            operation.errors.push(...imported.errors);
          } catch (error) {
            operation.errors.push({ src: source, error: error.message });
          }
        }
      }
      if (!['scan', 'reload', 'set-warnings'].includes(action)) {
        const deployed = await mods.deployRepo({ log: onProgress });
        operation.deployed = deployed.deployed;
        operation.errors.push(...deployed.errors);
        if (action === 'deploy') luaChanged = deployed.deployed.some(mod => mod.kind === 'azlua');
      }
      if (action === 'reload' || request.reload === true) {
        operation.reloadStatus = await reloadGame({ core, lib, gameDir, request, luaChanged,
          explicit: action === 'reload', onProgress });
      }
      const ok = operation.errors.length === 0;
      const error = operation.errors.slice(0, 3).map(item =>
        [item.src || item.name, item.error].filter(Boolean).join(': ')).join('\n');
      write({ ok, ...(ok ? {} : { error }), mods: usage.enrichMods(await core.scanMods(), { repoDir }), repoDir, ...operation, log });
      if (!ok) process.exitCode = 1;
      return;
    }
    const w32 = require(path.join(lib, 'win32.js'));
    if (cancelPath) {
      const waitForProcess = w32.waitForProcess;
      w32.waitForProcess = async (names, options = {}) => {
        const timeoutMs = options.timeoutMs == null ? 600000 : options.timeoutMs;
        const deadline = Date.now() + timeoutMs;
        for (;;) {
          throwIfCancelled();
          const remaining = Math.max(0, deadline - Date.now());
          const found = await waitForProcess(names, { ...options, timeoutMs: Math.min(200, remaining) });
          throwIfCancelled();
          if (found) return found;
          if (Date.now() >= deadline) return null;
        }
      };
    }
    if (action === 'inspect') {
      const engine = await core.inspectEngine();
      const preflight = await require(path.join(lib, 'inject.js')).preflight(gameDir, {
        dll: await core.resolveLoaderDll(),
      });
      write({ ok: engine.ok && preflight.blockers.length === 0, engine, preflight, repoDir });
      return;
    }
    throwIfCancelled();
    // The vendor launcher logs deployment errors and continues. Complete this
    // step first so an incompatible configuration cannot start the game.
    const deployment = await mods.deployRepo({ log: onProgress });
    if (deployment.errors.length) throw new Error(deployment.errors.map(item =>
      [item.src || item.name, item.error].filter(Boolean).join(': ')).join('\n'));
    // This worker handles one launch; reuse the checked deployment when the
    // vendor's launch path requests its automatic synchronization.
    mods.deployRepo = async () => deployment;
    const { result, verify } = await launchWithCabbirdDependencies({ core, w32, gameDir,
      loaderDll, dependencies: request.dependencies, onProgress });
    // Launcher mode retains gamePid from its first process even after handover.
    // Choose the latest surviving process whose main loader actually succeeded.
    const candidates = Array.isArray(result.alivePids)
      ? [...result.alivePids].reverse().filter(pid => (result.injections || []).some(
        injection => injection.pid === pid && injection.main && !injection.main.error))
      : [result.pid || result.gamePid];
    const pid = candidates.find(pid => Number.isInteger(pid) && pid > 0 && w32.isAlive(pid));
    const ok = result.ok === true && result.alive !== false && Number.isInteger(pid) && pid > 0;
    if (!ok) throw new Error(result.detail || 'The game exited during MOD launch');
    verify(pid);
    write({ ok: true, pid, log });
  } catch (error) {
    write({ ok: false, error: error.message, log });
    process.exitCode = 1;
  }
}

main().catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
