import { command, el, formatTime, getScripts } from '../assets/ui.js';

const MAX_LINES = 256;
const POLL_MS = 1000;

export function mount(container) {
  const select = el('select', { id: 'console-script' });
  const refresh = el('button', { type: 'button', textContent: 'Refresh' });
  const status = el('p', { className: 'status', textContent: 'Choose a script to view its console.' });
  const failure = el('p', { className: 'error', hidden: true });
  failure.setAttribute('role', 'alert');
  const runError = el('p', { className: 'error', hidden: true });
  const notice = el('p', { className: 'status', hidden: true });
  const empty = el('p', { className: 'empty', textContent: 'No installed scripts. Install a script in Scripts first.' });
  const output = el('div', { className: 'console-lines mono', tabIndex: 0 });
  output.setAttribute('role', 'log');
  output.setAttribute('aria-label', 'Script console output');
  output.setAttribute('aria-live', 'polite');
  output.setAttribute('aria-relevant', 'additions');
  container.append(el('section', { className: 'card stack' },
    el('h2', { className: 'section-title', textContent: 'Console' }),
    el('div', { className: 'toolbar row' },
      el('label', { htmlFor: select.id, textContent: 'Script' }), select, refresh),
    el('p', { className: 'muted', textContent: 'Live while this tab is visible. The latest 256 lines are kept per script.' }),
    status, failure, runError, notice, empty, output));

  const states = new Map();
  let selected = '';
  let active = false;
  let generation = 0;
  let timer = null;
  let inFlight = false;

  function stateFor(id) {
    if (!states.has(id)) {
      states.set(id, { runId: '', cursor: 0, lines: [], loaded: false, running: false,
        error: '', lost: 0, scrollTop: null, reset: false });
    }
    return states.get(id);
  }

  function lineNode(line) {
    const match = /^(?:\[)?(trace|debug|info|warn|warning|error|fatal|[diwe])(?:\]|[\s:])/i.exec(line.text);
    const code = match ? match[1].toLowerCase().replace('warning', 'warn') : 'info';
    const level = {d: 'debug', i: 'info', w: 'warn', e: 'error'}[code] || code;
    return el('div', { className: `console-line console-level-${level}`,
      textContent: `${formatTime(line.time)} · ${line.text}` });
  }

  function showStatus(state) {
    status.textContent = !state ? 'No script selected.' : !state.loaded ? 'Loading console…' :
      state.running ? 'Running · live output' : state.runId ? 'Not running · last run output' : 'This script has not run yet.';
    runError.hidden = !state || !state.error;
    runError.textContent = state && state.error ? `Script error: ${state.error}` : '';
    const notices = [];
    if (state && state.reset) notices.push('A different run was detected; previous output was cleared.');
    if (state && state.lost) notices.push(`${state.lost} earlier console line(s) were unavailable from the daemon.`);
    notice.textContent = notices.join(' ');
    notice.hidden = !notices.length;
    empty.hidden = Boolean(state && state.lines.length);
    empty.textContent = !state ? 'No installed scripts. Install a script in Scripts first.' :
      !state.loaded ? 'Waiting for console output…' : state.runId ? 'This run has no console output.' : 'No console output yet. Run this script from Scripts.';
    output.hidden = !state || !state.lines.length;
  }

  function showSelection() {
    failure.hidden = true;
    failure.textContent = '';
    output.replaceChildren();
    const state = selected ? stateFor(selected) : null;
    if (state) {
      const fragment = document.createDocumentFragment();
      for (const line of state.lines) fragment.append(lineNode(line));
      output.append(fragment);
    }
    showStatus(state);
    if (state) output.scrollTop = state.scrollTop === null ? output.scrollHeight : state.scrollTop;
  }

  function mayPoll() {
    return active && !document.hidden && Boolean(selected);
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
    const id = selected;
    const state = stateFor(id);
    inFlight = true;
    refresh.disabled = true;
    try {
      const data = await command(['console', id, String(state.cursor), state.runId]);
      if (epoch !== generation || !mayPoll() || selected !== id) return;
      if (!data || !Array.isArray(data.lines) || typeof data.runId !== 'string' ||
          !Number.isSafeInteger(data.cursor) || data.cursor < 0 || !Number.isSafeInteger(data.lost) || data.lost < 0 ||
          data.lines.some(line => !line || !Number.isSafeInteger(line.seq) || typeof line.text !== 'string')) {
        throw new Error('The daemon returned an invalid console response.');
      }
      const reset = data.reset || state.runId !== data.runId;
      const nearBottom = output.scrollHeight - output.clientHeight - output.scrollTop <= 32;
      const previousTop = output.scrollTop;
      let removedHeight = 0;
      if (reset) {
        state.reset = state.loaded;
        state.lines.length = 0;
        state.lost = 0;
        state.cursor = 0;
        output.replaceChildren();
      }
      const fragment = document.createDocumentFragment();
      for (const line of data.lines) {
        if (line.seq <= state.cursor) continue;
        state.lines.push(line);
        fragment.append(lineNode(line));
        state.cursor = line.seq;
      }
      if (state.lines.length > MAX_LINES) state.lines.splice(0, state.lines.length - MAX_LINES);
      while (output.childElementCount + fragment.childElementCount > MAX_LINES) {
        if (output.firstElementChild) {
          removedHeight += output.firstElementChild.getBoundingClientRect().height;
          output.firstElementChild.remove();
        } else {
          fragment.firstElementChild.remove();
        }
      }
      output.append(fragment);
      state.runId = data.runId;
      state.cursor = data.cursor;
      state.running = data.running;
      state.error = data.error;
      state.lost += data.lost;
      state.loaded = true;
      failure.hidden = true;
      failure.textContent = '';
      showStatus(state);
      output.scrollTop = nearBottom || reset ? output.scrollHeight : Math.max(0, previousTop - removedHeight);
      state.scrollTop = output.scrollTop;
    } catch (error) {
      if (epoch !== generation || !mayPoll() || selected !== id) return;
      failure.textContent = `Could not refresh console: ${error.message || String(error)}${state.loaded ? ' Displayed output is from the last successful refresh.' : ''}`;
      failure.hidden = false;
      if (!state.loaded) {
        status.textContent = 'Console unavailable.';
        empty.textContent = 'Use Refresh to retry, or check the daemon status in Home.';
      }
    } finally {
      inFlight = false;
      refresh.disabled = !selected;
      if (mayPoll()) timer = setTimeout(poll, epoch === generation ? POLL_MS : 0);
    }
  }

  function changed(scripts) {
    const names = new Set(scripts.map(script => script.name));
    for (const name of states.keys()) if (!names.has(name)) states.delete(name);
    const previous = selected;
    selected = names.has(selected) ? selected : scripts.length ? scripts[0].name : '';
    const optionsChanged = select.options.length !== Math.max(scripts.length, 1) ||
      (!scripts.length && select.options[0].value !== '') ||
      scripts.some((script, index) => select.options[index].value !== script.name);
    if (optionsChanged) {
      const fragment = document.createDocumentFragment();
      for (const script of scripts) fragment.append(el('option', { value: script.name, textContent: script.name }));
      if (!scripts.length) fragment.append(el('option', { value: '', textContent: 'No installed scripts' }));
      select.replaceChildren(fragment);
    }
    if (select.value !== selected) select.value = selected;
    select.disabled = !scripts.length;
    refresh.disabled = !selected || inFlight;
    if (previous !== selected) {
      showSelection();
      invalidate();
    }
  }

  select.addEventListener('change', () => {
    if (selected) stateFor(selected).scrollTop = output.scrollTop;
    selected = select.value;
    showSelection();
    invalidate();
  });
  refresh.addEventListener('click', invalidate);
  output.addEventListener('scroll', () => {
    if (selected) stateFor(selected).scrollTop = output.scrollTop;
  });
  const visibilityChanged = () => invalidate();
  changed(getScripts());
  showSelection();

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
    changed,
  };
}
