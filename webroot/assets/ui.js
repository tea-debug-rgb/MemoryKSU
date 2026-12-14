import {command} from './api.js';
export {command};
let scripts = [];
let refresh;
let noticeTimer;
export function el(tag, attributes = {}, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(attributes)) {
    if (value === undefined || value === null) continue;
    if (key === 'innerHTML' || key === 'outerHTML') throw new Error('Raw HTML is forbidden');
    if (key in node) node[key] = value;
    else node.setAttribute(key, String(value));
  }
  for (const child of children.flat(Infinity)) {
    if (child !== null && child !== undefined) node.append(child instanceof Node ? child : document.createTextNode(String(child)));
  }
  return node;
}
export function showError(error, source = null) {
  const message = error instanceof Error ? error.message : String(error);
  const modal = source?.closest('dialog');
  if (modal?.open) {
    let output = modal.querySelector('[data-dialog-error]');
    if (!output) {
      output = el('p', {className: 'error', role: 'alert', 'data-dialog-error': ''});
      modal.insertBefore(output, modal.lastElementChild);
    }
    output.textContent = message;
  } else notify(message, true);
}
export function notify(message, isError = false) {
  const box = document.getElementById('notice');
  clearTimeout(noticeTimer);
  box.hidden = false;
  box.className = isError ? 'notice error' : 'notice success';
  box.querySelector('p').textContent = message;
  box.setAttribute('role', isError ? 'alert' : 'status');
  if (!isError) noticeTimer = setTimeout(() => { box.hidden = true; }, 6000);
}
export function button(label, handler, className = '') {
  const node = el('button', {type: 'button', className}, label);
  node.addEventListener('click', async event => {
    if (node.disabled) return;
    node.disabled = true;
    try { await handler(event); }
    catch (error) { showError(error, node); }
    finally { node.disabled = false; }
  });
  return node;
}
export function formatTime(value) {
  const date = new Date(Number(value));
  return Number.isNaN(date.getTime()) ? 'Unknown time' : date.toLocaleString('en', {hour12: false});
}
export function getScripts() { return scripts; }
export async function refreshScripts() {
  if (!refresh) refresh = command(['list']).then(result => {
    scripts = result;
    window.dispatchEvent(new CustomEvent('memoryksu:state', {detail: scripts}));
    return scripts;
  }).finally(() => { refresh = null; });
  return refresh;
}
export function emitChanged() { window.dispatchEvent(new Event('memoryksu:changed')); }
