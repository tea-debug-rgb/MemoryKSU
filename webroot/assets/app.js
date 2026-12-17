import {mount as home} from '../tabs/home.js';
import {mount as scripts} from '../tabs/scripts.js';
import {mount as consoleTab} from '../tabs/console.js';
import {mount as history} from '../tabs/history.js';
import {refreshScripts} from './ui.js';
import {mount as settings} from '../tabs/settings.js';
import {pollReviews, disconnectReviews} from './reviews.js';

const panels = new Map([...document.querySelectorAll('main > section')].map(node => [node.id, node]));
const controllers = {home: home(panels.get('home')), scripts: scripts(panels.get('scripts')),
  console: consoleTab(panels.get('console')), history: history(panels.get('history')),
  settings: settings(panels.get('settings'))};
let active = 'home';
let timer;
let busy = false;
const connection = document.getElementById('connection');
const tabs = [...document.querySelectorAll('[data-tab]')];
function navigate(id) {
  if (!controllers[id] || id === active) return;
  controllers[active].deactivate();
  active = id;
  for (const [name, panel] of panels) panel.hidden = name !== id;
  for (const tab of tabs) {
    const selected = tab.dataset.tab === id;
    tab.setAttribute('aria-selected', String(selected)); tab.tabIndex = selected ? 0 : -1;
  }
  controllers[id].activate();
  window.scrollTo(0, 0);
}
for (const tab of tabs) {
  tab.addEventListener('click', () => navigate(tab.dataset.tab));
  tab.addEventListener('keydown', event => {
    if (!['ArrowLeft', 'ArrowRight', 'Home', 'End'].includes(event.key)) return;
    event.preventDefault();
    const current = tabs.indexOf(tab);
    const next = event.key === 'Home' ? 0 : event.key === 'End' ? tabs.length - 1 : (current + (event.key === 'ArrowRight' ? 1 : -1) + tabs.length) % tabs.length;
    tabs[next].click(); tabs[next].focus();
  });
}
window.addEventListener('memoryksu:state', event => {
  for (const controller of Object.values(controllers)) controller.changed?.(event.detail);
});
async function cycle() {
  clearTimeout(timer);
  if (busy || document.hidden) return;
  busy = true;
  try {
    await refreshScripts();
    await pollReviews();
    const ready = active !== 'home' || await controllers.home.status();
    connection.textContent = ready ? 'Connected' : 'Unavailable';
    connection.className = ready ? 'badge success' : 'badge error';
  } catch (error) {
    connection.textContent = 'Disconnected'; connection.className = 'badge error';
    disconnectReviews();
    controllers.settings.disconnected();
    if (active === 'home') await controllers.home.status();
  } finally {
    busy = false;
    if (!document.hidden) timer = setTimeout(cycle, 2000);
  }
}
window.addEventListener('memoryksu:changed', cycle);
document.addEventListener('visibilitychange', () => {
  clearTimeout(timer);
  if (!document.hidden) cycle();
});
document.getElementById('dismiss-notice').addEventListener('click', () => { document.getElementById('notice').hidden = true; });
controllers.home.activate();
cycle();
