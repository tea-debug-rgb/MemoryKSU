import {command, el, button, notify, emitChanged} from './ui.js';

export const capabilities = [[1, 'logs', 'Console output'], [2, 'overlay', 'Companion overlay output'],
  [4, 'sandbox-io', 'Own sandbox files'], [8, 'time-unlimited', 'Unlimited runtime until stopped'],
  [16, 'mcp-run', 'Allow agent-triggered runs']];
let pending = [];
let modal;
let current;
let mutating = false;
const deferred = new Set();
const key = review => JSON.stringify([review.id, review.revision]);
const indicator = button('Pending reviews', () => openReview(pending[0]), 'warning');
indicator.hidden = true;
document.querySelector('main').before(indicator);

function check(label) {
  const input = el('input', {type: 'checkbox'});
  return {input, node: el('label', {className: 'check'}, input, label)};
}
function code(title, text) {
  return el('details', {}, el('summary', {}, title), el('pre', {className: 'review-source mono'}, text));
}
function openReview(review) {
  if (!review || modal || document.querySelector('dialog[open]')) return;
  current = review;
  const packages = [];
  const grants = el('fieldset', {className: 'permission-group'}, el('legend', {}, 'Approve requested subset (unchecked = denied)'));
  for (const target of review.targets) {
    const group = el('div', {className: 'permission-target'}, el('strong', {className: 'mono'}, target.package));
    const choices = [];
    for (const [bit, label] of [[1, 'Read RAM'], [2, 'Write RAM']]) {
      if (!(target.requested & bit)) continue;
      const item = check(label + ' · requested' + ((target.granted & bit) ? ' · previously granted' : ''));
      choices.push({bit, input: item.input}); group.append(item.node);
    }
    if (!choices.length) group.append(el('p', {className: 'muted'}, 'No memory permissions requested.'));
    packages.push({name: target.package, choices}); grants.append(group);
  }
  if (!review.targets.length) grants.append(el('p', {className: 'muted'}, 'No target packages.'));
  const caps = [];
  for (const [bit, name, description] of capabilities) {
    if (!(review.capabilitiesRequested & bit)) continue;
    const item = check(name + ' · ' + description);
    caps.push({bit, input: item.input}); grants.append(item.node);
  }
  if (!review.capabilitiesRequested) grants.append(el('p', {className: 'muted'}, 'No capabilities requested.'));
  const mask = choices => choices.reduce((bits, item) => bits | (item.input.checked ? item.bit : 0), 0);
  async function decide(approve) {
    if (mutating) return;
    mutating = true;
    for (const control of modal.querySelectorAll('button, input')) control.disabled = true;
    try {
      await command(approve ? ['review-approve', review.id, review.revision, String(mask(caps)),
        ...packages.map(item => item.name + '=' + mask(item.choices))] : ['review-reject', review.id, review.revision]);
      modal.close();
      notify(approve ? 'Approved selected requests. Scripts remain disabled; enable/run separately.' : 'Submission rejected.');
      emitChanged();
    } finally {
      mutating = false;
      if (modal) for (const control of modal.querySelectorAll('button, input')) control.disabled = false;
    }
  }
  const later = button('Review later', () => { deferred.add(key(review)); modal.close(); });
  modal = el('dialog', {className: 'modal', 'aria-labelledby': 'review-title'},
    el('h2', {id: 'review-title'}, (review.kind === 'memory' ? 'Memory access review · ' : 'Script review · ') + review.name),
    el('p', {}, review.description || 'Agent-submitted request'),
    el('p', {className: 'warning small'}, 'Nothing is approved automatically. Review the complete source and every request. Another UI may show this review too; stale revisions cannot be approved.'),
    el('p', {className: 'mono small'}, 'Revision: ' + review.revision),
    el('p', {}, 'Runtime budget: ' + review.runtimeSeconds + ' seconds. time-unlimited only applies if explicitly granted.'),
    grants, code('Complete manifest', review.manifest), code('Complete source', review.source),
    code('Update diff (bounded by daemon)', review.diff || 'New submission; no update diff.'),
    el('div', {className: 'row dialog-actions'}, later, button('Reject', () => decide(false), 'danger'),
      button('Approve selected', () => decide(true), 'primary')));
  modal.addEventListener('cancel', event => { if (mutating) event.preventDefault(); else deferred.add(key(review)); });
  modal.addEventListener('close', () => { modal.remove(); modal = null; current = null; }, {once: true});
  document.body.append(modal); modal.showModal();
}
export async function pollReviews() {
  pending = await command(['reviews']);
  indicator.hidden = !pending.length;
  indicator.textContent = pending.length + ' pending review(s) · Review';
  if (current && !mutating && !pending.some(item => key(item) === key(current))) {
    modal.close(); notify('Review changed or was resolved elsewhere. Any replacement requires fresh review.', true);
  }
  const live = new Set(pending.map(key));
  for (const id of deferred) if (!live.has(id)) deferred.delete(id);
  if (!modal) openReview(pending.find(item => !deferred.has(key(item))));
}
export function disconnectReviews() {
  pending = []; indicator.hidden = true;
  if (modal && !mutating) modal.close();
}
