import {command, el, button, emitChanged} from '../assets/ui.js';
import {reportedBootState, startDaemon, companionInstalled, installCompanion, openCompanion} from '../assets/api.js';

export function mount(container) {
  const state = el('span', {className: 'badge'}, 'Checking');
  const version = el('p', {className: 'muted mono'}, 'Waiting for daemon');
  const error = el('p', {className: 'error', role: 'status', hidden: true});
  const details = el('dl', {className: 'facts'});
  const counts = [el('strong', {}, '—'), el('strong', {}, '—'), el('strong', {}, '—')];
  const boot = el('span', {}, 'Unknown');
  let bootRead = false;
  const companion = el('p', {className: 'muted', role: 'status'}, 'Checking companion installation');
  const install = button('Install / update companion', async () => {
    await installCompanion();
    companion.textContent = 'Installed. Open the companion to grant overlay access and approve KernelSU root.';
    open.disabled = false;
  }, 'secondary');
  const open = button('Open companion', async () => { await openCompanion(); }, 'secondary');
  open.disabled = true;
  let companionRead = false;
  container.append(
    el('div', {className: 'section-title'}, el('div', {}, el('h2', {}, 'Overview'), el('p', {className: 'muted'}, 'Your scripts. Your permissions.'))),
    el('article', {className: 'card daemon-card'}, el('div', {className: 'row spread'}, el('h3', {}, 'Memory daemon'), state), version, error,
      button('Start daemon', async () => { await startDaemon(); emitChanged(); }, 'secondary'), details),
    el('div', {className: 'stats'}, ...['Installed', 'Enabled', 'Running'].map((label, index) => el('div', {className: 'card stat'}, counts[index], el('span', {className: 'muted'}, label)))),
    el('article', {className: 'card safety-card'}, el('span', {className: 'eyebrow'}, 'SAFETY BOUNDARY'),
      el('h3', {}, 'RAM access only. No boot-chain writes.'),
      el('p', {className: 'muted'}, 'No partitions, mounts, global SELinux changes or reboots. Every script write requires approval and is logged before it happens.')),
    el('article', {className: 'card'}, el('h3', {}, 'Environment'),
      el('dl', {className: 'facts'}, el('dt', {}, 'Root interface'), el('dd', {}, 'KernelSU WebUI'), el('dt', {}, 'Reported boot state'), el('dd', {}, boot),
        el('dt', {}, 'Root persistence'), el('dd', {}, 'Not inferred from boot properties')),
      el('p', {className: 'muted small'}, 'Locked-bootloader temporary-root setups use the same module. Reported properties can be overridden; they are not proof of device integrity.')),
    el('article', {className: 'card'}, el('h3', {}, 'Floating controls'), companion,
      el('p', {className: 'muted'}, 'Install a separate MemoryKSU companion app for the floating button, script toggles and live console. Installation happens only when you tap below. Updates require the same signing key. Module uninstall removes this app.'),
      install, open,
      el('p', {className: 'muted small'}, 'Primary Android user only. Grant overlay access in Android Settings and root access separately in KernelSU. Script permissions are approved here, never by the companion.')),
    el('article', {className: 'card'}, el('h3', {}, 'Runtime limits'),
      el('p', {className: 'muted'}, '64 MiB per Lua VM · manifest budget 1–3600 seconds (default 30) · approved time-unlimited removes the cap · 4 concurrent scripts.'))
  );
  return {
    activate() {}, deactivate() {},
    changed(scripts) {
      counts[0].textContent = String(scripts.length);
      counts[1].textContent = String(scripts.filter(s => s.enabled).length);
      counts[2].textContent = String(scripts.filter(s => s.running).length);
    },
    async status() {
      if (!companionRead) {
        try {
          const installed = await companionInstalled();
          companion.textContent = installed ? 'Companion installed. Open it to manage floating controls.' : 'Companion not installed.';
          open.disabled = !installed;
          companionRead = true;
        } catch (reason) { companion.textContent = reason.message; }
      }
      try {
        const info = await command(['info']);
        state.textContent = 'Running'; state.className = 'badge success';
        version.textContent = 'v' + info.version + ' · build ' + info.build;
        error.hidden = true;
        details.replaceChildren(el('dt', {}, 'Process'), el('dd', {className: 'mono'}, String(info.pid)), el('dt', {}, 'SELinux context'), el('dd', {className: 'mono'}, info.context));
        if (!bootRead) {
          const property = await reportedBootState();
          boot.textContent = property === 'green' || property === 'yellow' ? 'Locked (reported ' + property + ')' : property === 'orange' ? 'Unlocked (reported orange)' : 'Unknown (' + (property || 'not reported') + ')';
          bootRead = true;
        }
        return true;
      } catch (reason) {
        state.textContent = 'Unavailable'; state.className = 'badge error';
        error.textContent = reason.message; error.hidden = false;
        return false;
      }
    }
  };
}
