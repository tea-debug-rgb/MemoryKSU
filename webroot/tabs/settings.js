import {command, el, button, notify, emitChanged} from '../assets/ui.js';

export function mount(container) {
  let active = false, loading = false, changing = false;
  const state = el('p', {className: 'status', role: 'status'}, 'MCP status not loaded.');
  const address = el('input', {id: 'mcp-address', type: 'text', inputMode: 'decimal', placeholder: '192.168.1.20', autocomplete: 'off'});
  const port = el('input', {id: 'mcp-port', type: 'number', min: 0, max: 65535, value: '0'});
  const url = el('input', {id: 'mcp-url', type: 'text', readOnly: true, autocomplete: 'off'});
  const token = el('textarea', {id: 'mcp-token', rows: 3, readOnly: true, spellcheck: false, autocomplete: 'off'});
  const clear = () => { url.value = ''; token.value = ''; };
  function display(status) {
    const enabled = status.enabled === true;
    state.textContent = enabled ? 'MCP enabled · Wi-Fi LAN only' : 'MCP disabled (default after daemon restart)';
    enable.disabled = enabled || changing; disable.disabled = !enabled || changing;
    address.disabled = port.disabled = enabled || changing;
    if (enabled) {
      address.value = status.address; port.value = String(status.port);
      url.value = status.url; token.value = status.token;
    } else clear();
  }
  async function refresh() {
    if (loading || changing || !active) return;
    loading = true;
    try { const status = await command(['mcp-status']); if (active) display(status); }
    catch (error) { clear(); state.textContent = 'MCP unavailable: ' + error.message; enable.disabled = disable.disabled = true; }
    finally { loading = false; }
  }
  async function change(on) {
    if (loading || changing) return;
    if (on) {
      const parts = address.value.trim().split('.');
      if (parts.length !== 4 || parts.some(part => !/^(0|[1-9]\d{0,2})$/.test(part) || Number(part) > 255))
        throw new Error('Enter the device’s actual Wi-Fi IPv4 address. Wildcard, cellular and VPN binds are rejected by the daemon.');
      if (!/^\d+$/.test(port.value) || Number(port.value) > 65535) throw new Error('Port must be an integer from 0 to 65535.');
    }
    changing = true; enable.disabled = disable.disabled = true; clear();
    try {
      await command(on ? ['mcp-enable', address.value.trim(), String(Number(port.value))] : ['mcp-disable']);
      notify(on ? 'MCP enabled. Use the actual URL and private token below.' : 'MCP disabled. Pairing token invalidated.');
    } finally { changing = false; await refresh(); emitChanged(); }
  }
  const enable = button('Enable MCP', () => change(true), 'primary');
  const disable = button('Disable MCP', () => change(false), 'danger');
  enable.disabled = disable.disabled = true;
  container.append(el('div', {className: 'section-title'}, el('h2', {}, 'Settings')),
    el('article', {className: 'card'}, el('h3', {}, 'Script runtime'),
      el('p', {}, 'Default budget: 30 seconds. Set runtime_seconds = 1..3600 in each manifest.'),
      el('p', {className: 'muted small'}, 'Only an explicitly requested and user-approved time-unlimited permission removes the cap. Stop remains available.')),
    el('article', {className: 'card'}, el('h3', {}, 'MCP · explicit LAN pairing'), state,
      el('p', {className: 'muted small'}, 'Off by default. Enter this device’s Wi-Fi IPv4 address; port 0 chooses an available port. Enabling rotates the token. No router or firewall changes are made.'),
      el('label', {htmlFor: 'mcp-address'}, 'Wi-Fi IPv4 address'), address,
      el('label', {htmlFor: 'mcp-port'}, 'Port (0 = automatic)'), port,
      el('div', {className: 'row'}, enable, disable, button('Refresh status', refresh)),
      el('label', {htmlFor: 'mcp-url'}, 'Manual MCP URL'), url,
      el('label', {htmlFor: 'mcp-token'}, 'Pairing token · private'), token,
      el('p', {className: 'warning small'}, 'Configure your own agent with this URL and Authorization: Bearer <token>. Treat the token as a password. It is never advertised by mDNS or stored by this WebUI.'),
      el('p', {className: 'muted small'}, 'Manual connection works without the companion. While the floating companion is active, it advertises only an actually enabled daemon using Android NSD (_memoryksu._tcp). Agent submissions require a fresh explicit review; approval leaves scripts disabled. Enable/run separately in Scripts.')));
  return {activate() { active = true; refresh(); }, deactivate() { active = false; clear(); },
    changed() { refresh(); }, disconnected() { clear(); state.textContent = 'Daemon disconnected.'; enable.disabled = disable.disabled = true; }};
}
