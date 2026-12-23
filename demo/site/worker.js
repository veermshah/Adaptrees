// Runs the C++ trees off the main thread.  Each message names one call.
import createTrees from './trees.mjs';

const ready = createTrees();

// C++ escapes every non-ASCII byte separately, so rebuild the UTF-8 here.
const utf8 = new TextDecoder();
const text = (s) => utf8.decode(Uint8Array.from(s, (c) => c.charCodeAt(0)));
const parse = (json) =>
  JSON.parse(json, (_, v) => (typeof v === 'string' ? text(v) : v));

const median = (a) => [...a].sort((x, y) => x - y)[a.length >> 1];

const api = {
  useDataset: (m, id, n) => {
    const count = m.ccall('use_dataset', 'number', ['number', 'number'], [id, n]);
    m.ccall('build', null, [], []);
    return count;
  },
  useText: (m, value) => {
    const ptr = m.stringToNewUTF8(value);
    const count = m.ccall('use_text', 'number', ['number'], [ptr]);
    m._free(ptr);
    if (count > 0) m.ccall('build', null, [], []);
    return count;
  },
  stats: (m) => parse(m.ccall('stats', 'string', [], [])),
  keyAt: (m, i) => parse(m.ccall('key_at', 'string', ['number'], [i])),
  page: (m, id) => parse(m.ccall('page_json', 'string', ['number'], [id])),
  trace: (m, key) => parse(m.ccall('trace', 'string', ['string'], [key])),

  // Time every operation on both trees, three rounds, taking turns.
  race: (m, id, n) => {
    m.ccall('use_dataset', 'number', ['number', 'number'], [id, n]);
    const ms = [0, 1, 2].map(() => [[], []]);
    const sums = [0, 1, 2].map(() => [0, 0]);
    for (let round = 0; round < 3; round++) {
      for (let op = 0; op < 3; op++) {
        for (let turn = 0; turn < 2; turn++) {
          const tree = (round + turn) % 2;
          ms[op][tree].push(m.ccall('run', 'number', ['number', 'number'], [tree, op]));
          sums[op][tree] = op ? m.ccall('checksum', 'number', [], []) : 0;
        }
      }
      self.postMessage({ progress: round + 1 });
    }
    return {
      ms: ms.map((op) => op.map(median)),
      agree: sums.every(([a, b]) => a === b),
      stats: api.stats(m),
    };
  },
};

self.onmessage = async ({ data: { id, call, args } }) => {
  try {
    const m = await ready;
    self.postMessage({ id, result: api[call](m, ...args) });
  } catch (error) {
    self.postMessage({ id, error: String(error) });
  }
};
