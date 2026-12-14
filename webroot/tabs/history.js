import { command, el, formatTime, getScripts } from '../assets/ui.js';

const POLL_MS = 2000;

// jni/mem/wal.cpp: W/R <unix milliseconds> <script actor> ... .
// Parsing supplies display metadata only; the complete original record stays visible.
function writeRecord(raw) {
  const match = /^([WR])\s+(\d+)\s+(\S+)(?:\s|$)/.exec(raw);
  const time = match ? Number(match[2]) : null;
  return { raw, time: Number.isSafeInteger(time) ? time : null, script: match ? match[3] : '' };
}

function newestFirst(a, b) {
  return (b.time || 0) - (a.time || 0);
}

export function mount(container) {
  const kind = el('select', { id: 'history-kind' },
    el('option', { value: 'activity', textContent: 'Activity' }),
    el('option', { value: 'writes', textContent: 'Memory writes' }));
  const script = el('select', { id: 'history-script' });
  const refresh = el('button', { type: 'button', textContent: 'Refresh' });
  const status = el('p', { className: 'status', textContent: 'History loads when this tab is opened.' });
  const failure = el('p', { className: 'error', hidden: true });
  failure.setAttribute('role', 'alert');
  const truncated = el('p', { className: 'muted', hidden: true });
  const empty = el('p', { className: 'empty', textContent: 'No history loaded yet.' });
  const records = el('ol', { className: 'list stack history-records' });
  records.setAttribute('aria-label', 'History records, newest first');
  container.append(el('section', { className: 'card stack' },
    el('h2', { className: 'section-title', textContent: 'History' }),
    el('div', { className: 'toolbar row' },
      el('label', { htmlFor: kind.id, textContent: 'Show' }), kind,
      el('label', { htmlFor: script.id, textContent: 'Script / actor' }), script, refresh),
    el('p', { className: 'muted', textContent: 'Persistent daemon records, newest first. Memory writes include write-ahead intents and their recorded outcomes.' }),
    status, failure, truncated, empty, records));

  let scripts = getScripts();
  let events = [];
  let writes = [];
  let loaded = false;
  let active = false;
  let generation = 0;
  let timer = null;
  let inFlight = false;
  let signature = '';

  function updateScripts() {
    const previous = script.value;
    const names = new Set(scripts.map(entry => entry.name));
    for (const event of events) if (event.script) names.add(event.script);
    for (const record of writes) if (record.script) names.add(record.script);
    // Keep an explicitly selected removed script filter until the user clears it.
    if (previous) names.add(previous);
    const sorted = [...names].sort();
    if (script.options.length === sorted.length + 1 &&
        sorted.every((name, index) => script.options[index + 1].value === name)) return;
    const fragment = document.createDocumentFragment();
    fragment.append(el('option', { value: '', textContent: 'All scripts / actors' }));
    for (const name of sorted) fragment.append(el('option', { value: name, textContent: name }));
    script.replaceChildren(fragment);
    script.value = previous;
  }

  function render() {
    const memoryWrites = kind.value === 'writes';
    const source = memoryWrites ? writes : events;
    const selected = script.value;
    const fragment = document.createDocumentFragment();
    let count = 0;
    for (const record of source) {
      if (selected && record.script !== selected) continue;
      const row = el('li', { className: 'history-record stack' });
      if (memoryWrites) {
        if (record.time !== null) row.append(el('span', { className: 'muted', textContent: formatTime(record.time) }));
        row.append(el('pre', { className: 'mono history-raw', textContent: record.raw }));
      } else {
        row.append(el('div', { className: 'row' },
          el('span', { className: 'muted', textContent: formatTime(record.time) }),
          el('span', { className: 'badge', textContent: record.kind }),
          el('span', { className: 'mono', textContent: record.script || 'Daemon' })));
        if (record.detail) row.append(el('p', { textContent: record.detail }));
      }
      fragment.append(row);
      count += 1;
    }
    records.replaceChildren(fragment);
    empty.hidden = count > 0;
    empty.textContent = !loaded ? 'No history loaded yet.' : selected ?
      `No ${memoryWrites ? 'memory-write records' : 'activity records'} for ${selected} in the returned journal window.` :
      memoryWrites ? 'The daemon has no recorded memory writes in the returned journal window.' : 'The daemon has no activity records in the returned journal window.';
    if (loaded) status.textContent = `${count} ${memoryWrites ? 'memory-write' : 'activity'} record(s) · newest first · live while visible`;
  }

  function mayPoll() {
    return active && !document.hidden;
  }

  function invalidate() {
    generation += 1;
    clearTimeout(timer);
    timer = null;
    if (mayPoll() && !inFlight) void poll();
  }

  async function poll() {
    if (!mayPoll() || inFlight) return;
    const epoch = generation;
    inFlight = true;
    refresh.disabled = true;
    if (!loaded) status.textContent = 'Loading persistent history…';
    try {
      const data = await command(['history', '100']);
      if (epoch !== generation || !mayPoll()) return;
      if (!data || !Array.isArray(data.events) || !Array.isArray(data.writes) ||
          data.writes.some(line => typeof line !== 'string') ||
          data.events.some(event => !event || !Number.isFinite(event.time) || typeof event.kind !== 'string' ||
            typeof event.script !== 'string' || typeof event.detail !== 'string')) {
        throw new Error('The daemon returned an invalid history response.');
      }
      const nextSignature = JSON.stringify(data);
      if (nextSignature === signature) {
        failure.hidden = true;
        return;
      }
      signature = nextSignature;
      events = data.events.sort(newestFirst);
      writes = data.writes.map(writeRecord).sort(newestFirst);
      loaded = true;
      updateScripts();
      render();
      truncated.hidden = !data.truncated;
      truncated.textContent = data.truncated ? 'Only a bounded journal window was returned. Older records may have rotated out; filters apply to this window only.' : '';
      failure.hidden = true;
      failure.textContent = '';
    } catch (error) {
      if (epoch !== generation || !mayPoll()) return;
      failure.textContent = `Could not refresh history: ${error.message || String(error)}${loaded ? ' Displayed records are from the last successful refresh.' : ''}`;
      failure.hidden = false;
      if (!loaded) {
        status.textContent = 'History unavailable.';
        empty.textContent = 'Use Refresh to retry, or check the daemon status in Home.';
      }
    } finally {
      inFlight = false;
      refresh.disabled = false;
      if (mayPoll()) timer = setTimeout(poll, epoch === generation ? POLL_MS : 0);
    }
  }

  function filterChanged() {
    render();
    invalidate();
  }

  kind.addEventListener('change', filterChanged);
  script.addEventListener('change', filterChanged);
  refresh.addEventListener('click', invalidate);
  const visibilityChanged = () => invalidate();
  updateScripts();

  return {
    activate() {
      if (active) return;
      active = true;
      document.addEventListener('visibilitychange', visibilityChanged);
      invalidate();
    },
    deactivate() {
      active = false;
      document.removeEventListener('visibilitychange', visibilityChanged);
      invalidate();
    },
    changed(nextScripts) {
      scripts = nextScripts;
      updateScripts();
    },
  };
}
