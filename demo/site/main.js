const $ = (id) => document.getElementById(id);
const nf = new Intl.NumberFormat('en-US');
const EXPLORE_KEYS = 100000;
const RACE_KEYS = 250000;
const CARDS = 7;
const NAMES = { 0: 'numbers', 1: 'URLs', 2: 'article titles' };
const still = matchMedia('(prefers-reduced-motion: reduce)');

// ---- worker calls -----------------------------------------------------------
// The race gets its own worker so it never disturbs the tree being explored.
function connect(onProgress = () => {}) {
  const worker = new Worker('worker.js', { type: 'module' });
  const waiting = new Map();
  let next = 0;
  const failAll = (why) => {
    for (const { reject } of waiting.values()) reject(new Error(why));
    waiting.clear();
  };
  worker.onmessage = ({ data }) => {
    if (data.progress) return onProgress(data.progress);
    const w = waiting.get(data.id);
    waiting.delete(data.id);
    if (data.error) w.reject(new Error(data.error));
    else w.resolve(data.result);
  };
  worker.onerror = (e) => failAll(e.message || 'The C++ code did not load.');
  return (call, ...args) =>
    new Promise((resolve, reject) => {
      waiting.set(++next, { resolve, reject });
      worker.postMessage({ id: next, call, args });
    });
}
const explore = connect();
let raceCall = null;

function el(tag, props = {}, ...children) {
  const node = Object.assign(document.createElement(tag), props);
  node.append(...children);
  return node;
}
const bytes = (s) => new TextEncoder().encode(s).length;

// ---- drawers ----------------------------------------------------------------
let keyCount = 0;
let cutTimer = 0;

function playCut() {
  clearTimeout(cutTimer);
  const box = $('drawers').lastElementChild;
  box.classList.remove('cut');
  $('plate').style.opacity = 0;
  cutTimer = setTimeout(() => {
    box.classList.add('cut');
    $('plate').style.opacity = 1;
  }, still.matches ? 0 : 1100);
}

function showDrawer(page) {
  const { prefix, slots } = page;
  const n = slots.length;
  const shown = slots.slice(0, CARDS);
  const card = (rest, i, tabbed) => {
    const shared = el('span', { className: 'shared', textContent: prefix });
    shared.style.setProperty('--w', `${prefix.length + 1}ch`);
    shared.style.setProperty('--i', i);
    const li = el('li', {}, shared);
    if (tabbed) {
      li.append(el('span', { className: 'tabbed', textContent: rest.slice(0, 4) }),
                el('span', { textContent: rest.slice(4) }));
    } else li.append(el('span', { textContent: rest }));
    return li;
  };
  $('cards-old').replaceChildren(...shown.map((s, i) => card(s.suffix, i, false)));
  $('cards-new').replaceChildren(...shown.map((s, i) => card(s.suffix, i, true)));
  $('plate').textContent = prefix || 'nothing shared yet';

  const rest = slots.reduce((sum, s) => sum + bytes(s.suffix), 0);
  const once = bytes(prefix);
  const tally = (id, count, words) =>
    $(id).replaceChildren(el('b', { textContent: nf.format(count) }), words);
  tally('tally-old', rest + once * n, ` bytes of key text for these ${n} keys`);
  tally('tally-new', rest + once, ` bytes of key text for the same ${n} keys`);
  $('drawer-note').textContent = prefix
    ? `A real page from a tree holding ${nf.format(keyCount)} keys. The first ${Math.min(CARDS, n)} of its ${n} cards are showing.`
    : `All ${n} keys still fit on one page. Shared text is cut the first time a page fills up and splits, so add more keys to see it.`;
  playCut();
}

async function openDrawer() {
  const key = await explore('keyAt', Math.floor(Math.random() * keyCount));
  const { steps } = await explore('trace', key);
  showDrawer(await explore('page', steps.at(-1).page));
  return key;
}

// ---- lookup -----------------------------------------------------------------
const plural = (n, one, many = `${one}s`) => `${n} ${n === 1 ? one : many}`;

function showStop(step, page, depth, last) {
  const n = page.slots.length;
  const strip = el('div', { className: 'slots' });
  if (!step.prefixMiss) {
    const range = el('i');
    range.style.left = `${(step.lo / n) * 100}%`;
    range.style.width = `${((step.hi - step.lo) / n) * 100}%`;
    strip.append(range);
  }
  for (const p of step.probes) {
    const mark = el('u', { className: p.text ? 'txt' : '' });
    mark.style.left = `${((p.slot + 0.5) / n) * 100}%`;
    strip.append(mark);
  }
  const byText = step.probes.filter((p) => p.text).length;
  const ruledOut = n - (step.hi - step.lo);
  let story;
  if (step.prefixMiss) story = 'The label alone shows the key sorts outside this page, so no entry was compared.';
  else {
    story = ruledOut > 0 ? `The hints rule out ${ruledOut} of ${n} entries. ` : `The hints can’t narrow these ${n} entries. `;
    story += `${plural(step.probes.length, 'comparison')} left, and ${byText || 'none'} of them read key text.`;
  }
  const title = last ? 'Leaf page' : depth === 0 ? 'Top page' : 'Middle page';
  const label = el('span', { className: 'label' });
  if (page.prefix) label.append('Label: ', el('b', { textContent: page.prefix }));
  else label.append('No shared text on this page');
  const li = el('li', { className: 'stop' }, el('h3', { textContent: title }), label, strip,
    el('p', { textContent: story }));
  if (step.probes.length) {
    const list = el('ol');
    for (const p of step.probes) {
      const s = page.slots[p.slot].suffix;
      const where = p.cmp === 0 ? 'found' : p.cmp > 0 ? 'go left' : 'go right';
      list.append(el('li', {}, el('b', { textContent: s.slice(0, 4) }), `${s.slice(4)} → ${where}`));
    }
    li.append(el('details', {}, el('summary', { textContent: 'Entries it looked at' }), list));
  }
  return li;
}

let lookupTurn = 0;
async function find(key) {
  const turn = ++lookupTurn;
  const t = await explore('trace', key);
  const pages = await Promise.all(t.steps.map((s) => explore('page', s.page)));
  if (turn !== lookupTurn) return;
  const end = t.steps.at(-1);
  // Landing on a slot is followed by one equality check, as in the baseline.
  const finalCheck = end.pos < pages.at(-1).slots.length && !end.prefixMiss ? 1 : 0;
  const ours = t.steps.reduce((n, s) => n + s.probes.filter((p) => p.text).length, 0) + finalCheck;
  $('verdict').textContent =
    `${end.exact ? 'Found.' : 'Not in the index.'} Adaptrees compared key text ${plural(ours, 'time')}. The textbook tree did it ${plural(t.baselineTextCompares, 'time')}.`;
  $('path').replaceChildren(...t.steps.map((s, i) => showStop(s, pages[i], i, i === pages.length - 1)));
  drawBytes(pages.at(-1));
}

// ---- byte map ---------------------------------------------------------------
const KINDS = [
  ['Page header and hints', '#d3ab52'],
  ['Shared text, stored once', '#b93a25'],
  ['Room reserved for shared text', '#efd6cd'],
  ['Entries, 16 bytes each', '#1f5f6b'],
  ['Free space', '#ffffff'],
  ['The rest of each key', '#a98350'],
];
let map = null;
let focusKind = -1;

function drawBytes(page) {
  const kind = new Uint8Array(4096).fill(4);
  kind.fill(0, 0, page.header);
  kind.fill(2, page.header, page.slotsStart);
  kind.fill(1, page.header, page.header + bytes(page.prefix));
  kind.fill(3, page.slotsStart, page.slotEnd);
  kind.fill(5, page.payloadStart);
  map = kind;
  focusKind = -1;
  const counts = KINDS.map((_, k) => kind.reduce((n, v) => n + (v === k), 0));
  $('legend').replaceChildren(...KINDS.map(([name, color], k) => {
    const swatch = el('i');
    swatch.style.background = color;
    const b = el('button', { type: 'button' }, swatch, name,
      el('output', { textContent: `${nf.format(counts[k])} bytes` }));
    b.setAttribute('aria-pressed', 'false');
    b.onclick = () => {
      focusKind = focusKind === k ? -1 : k;
      [...$('legend').children].forEach((c, i) => c.setAttribute('aria-pressed', String(i === focusKind)));
      paint();
    };
    return b;
  }));
  $('bytes').setAttribute('aria-label',
    `Map of one page. ${KINDS.map(([name], k) => `${name}: ${counts[k]} bytes`).join('. ')}.`);
  paint();
}

function paint() {
  const c = $('bytes').getContext('2d');
  const size = 12;
  c.fillStyle = '#e3e6df';
  c.fillRect(0, 0, 768, 768);
  for (let i = 0; i < 4096; i++) {
    c.globalAlpha = focusKind < 0 || focusKind === map[i] ? 1 : 0.13;
    c.fillStyle = KINDS[map[i]][1];
    c.fillRect((i % 64) * size, (i >> 6) * size, size - 1, size - 1);
  }
  c.globalAlpha = 1;
}

// ---- race -------------------------------------------------------------------
const EVENTS = [
  `File ${nf.format(RACE_KEYS)} keys`,
  `Look up ${nf.format(RACE_KEYS)} random keys`,
  'Read 100 keys in order, 10,000 times',
  'Memory each index takes',
];

function bar(name, ours) {
  const fill = el('div', { className: 'fill' });
  const out = el('output');
  return { fill, out, row: el('div', { className: ours ? 'bar ours' : 'bar' },
    el('span', { textContent: name }), el('div', { className: 'track' }, fill), out) };
}
const lanes = EVENTS.map((title) => {
  const verdict = el('em');
  const ours = bar('Adaptrees', true);
  const theirs = bar('Textbook', false);
  $('lanes').append(el('div', { className: 'lane' },
    el('h3', {}, title, verdict), ours.row, theirs.row));
  return { verdict, bars: [ours, theirs] };
});

function clearLanes() {
  for (const { verdict, bars } of lanes) {
    verdict.textContent = '';
    for (const b of bars) {
      b.fill.getAnimations().forEach((a) => a.cancel());
      b.fill.style.transform = '';
      b.out.textContent = '';
    }
  }
}

function replay(lane, values, format, words) {
  const worst = Math.max(...values);
  const ratio = values[1] / values[0];
  const runs = lane.bars.map((b, i) => {
    const end = `scaleX(${values[i] / worst})`;
    b.fill.style.transform = end;
    // Same pace for both, so the shorter bar really does stop first.
    const run = b.fill.animate([{ transform: 'scaleX(0)' }, { transform: end }],
      { duration: still.matches ? 0 : 1500 * (values[i] / worst) });
    return run.finished.then(() => { b.out.textContent = format(values[i]); }, () => {});
  });
  return Promise.all(runs).then(() => {
    const near = Math.abs(ratio - 1) < 0.03;
    lane.verdict.className = !near && ratio < 1 ? 'slow' : '';
    lane.verdict.textContent = near ? 'about even'
      : ratio > 1 ? `${ratio.toFixed(2)}× ${words[0]}` : `${(1 / ratio).toFixed(2)}× ${words[1]}`;
  });
}

let raceSet = 2;
let racing = false;
function describeRace() {
  $('race-what').textContent = `${nf.format(RACE_KEYS)} ${NAMES[raceSet]}`;
}

$('go').onclick = async () => {
  racing = true;
  $('go').disabled = true;
  clearLanes();
  $('race-msg').textContent = 'Running round 1 of 3…';
  raceCall ??= connect((round) => {
    if (round < 3) $('race-msg').textContent = `Running round ${round + 1} of 3…`;
  });
  try {
    const r = await raceCall('race', raceSet, RACE_KEYS);
    const ms = (v) => `${v < 10 ? v.toFixed(1) : Math.round(v)} ms`;
    const mb = (v) => `${(v / 1e6).toFixed(1)} MB`;
    const memory = [r.stats.adaptiveBytes, r.stats.baselineBytes];
    $('race-msg').textContent = r.agree
      ? 'Done. Both trees returned the same answers.'
      : 'The two trees disagreed, so ignore these times and please report it.';
    await Promise.all([
      ...r.ms.map((pair, i) => replay(lanes[i], pair, ms, ['faster', 'slower'])),
      replay(lanes[3], memory, mb, ['smaller', 'larger']),
    ]);
    $('go').textContent = 'Race again';
  } catch {
    $('race-msg').textContent = 'The race stopped: this browser ran out of room or blocked the code. Reload the page to try again.';
  }
  racing = false;
  $('go').disabled = false;
};

// ---- choosing keys ----------------------------------------------------------
async function fill(load) {
  $('picker').disabled = true;
  try {
    const count = await load();
    if (count <= 0) return count;
    keyCount = count;
    const key = await openDrawer();
    $('key').value = key;
    await find(key);
    return count;
  } catch {
    $('drawer-note').textContent = 'The C++ code could not start in this browser. The measured results are further down the page.';
    return 0;
  } finally {
    $('picker').disabled = false;
  }
}

$('picker').onchange = ({ target }) => {
  const own = target.value === 'own';
  $('own').hidden = !own;
  if (own) return $('own-text').focus();
  if (!racing) {
    raceSet = Number(target.value);
    describeRace();
    clearLanes();
    $('race-msg').textContent = '';
  }
  fill(() => explore('useDataset', Number(target.value), EXPLORE_KEYS));
};

$('own').onsubmit = async (e) => {
  e.preventDefault();
  $('own-msg').textContent = '';
  const count = await fill(() => explore('useText', $('own-text').value));
  if (count > 0) $('own-msg').textContent = `Filed ${plural(nf.format(count), 'different key', 'different keys').replace(/^1 different keys/, '1 different key')}. The race below still uses ${NAMES[raceSet]}, because small lists finish too fast to time.`;
  else if (count < 0) $('own-msg').textContent = `One line is ${nf.format(-count)} bytes long. The limit is 1,236, a third of a page.`;
  else $('own-msg').textContent = 'Add at least one line first.';
};

$('own-sample').onclick = () => {
  const parts = ['auth', 'billing', 'catalog', 'orders', 'search', 'shipping'];
  const files = ['client', 'controller', 'errors', 'handler', 'index', 'model', 'queries', 'routes', 'schema', 'types'];
  const lines = [];
  for (const a of parts) for (const b of parts) for (const f of files) {
    lines.push(`/home/dev/projects/storefront/packages/${a}/src/features/${b}/${f}.ts`);
  }
  $('own-text').value = lines.join('\n');
  $('own').requestSubmit();
};

$('cut').onclick = playCut;
$('other').onclick = openDrawer;
$('find').onsubmit = (e) => { e.preventDefault(); find($('key').value); };
$('random').onclick = async () => {
  $('key').value = await explore('keyAt', Math.floor(Math.random() * keyCount));
  find($('key').value);
};

describeRace();
document.querySelector('input[name=set][value="2"]').checked = true;
fill(() => explore('useDataset', 2, EXPLORE_KEYS));
