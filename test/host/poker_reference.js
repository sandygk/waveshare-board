// Runs the Poker prototype page's own game code (the design Sandy approved) under node and writes what it does
// as C++ data for test_poker.cpp: the 21 state mockups with their keys and screens, opponent decisions from a
// seeded random source, and whole seeded matches driven by a fixed list of key presses. The page is read, never
// changed; regenerate after a design change with
//
//     node test/host/poker_reference.js "$BENCH_PAGES_DIR/poker-design/index.html" test/host/poker_reference.inc
'use strict';
const fs = require('fs');

const [pagePath, outPath] = process.argv.slice(2);
if (!pagePath || !outPath) {
  console.error('usage: node poker_reference.js PAGE.html OUT.inc');
  process.exit(2);
}
const html = fs.readFileSync(pagePath, 'utf8');
const lines = html.split('\n');
const find = (re, from = 0) => {
  for (let i = from; i < lines.length; i++) if (re.test(lines[i])) return i;
  throw new Error('not in the page: ' + re);
};
const slice = (a, b) => lines.slice(a, b).join('\n');
// The page's game code, its view code and its mockups, cut at its own section comments.
const rules = slice(find(/\/\* -+ cards and the hand evaluator/), find(/\/\* -+ drawing:/));
const view = slice(find(/^const TAB_X=/), find(/^function fitText/));
const withStateLine = lines[find(/^function withState/)];
const mocks = slice(find(/\/\* -+ the mockups/), find(/^const mockStates=/));

// One fresh copy of the page's code per run, seeded like the page's ?seed=N. later() timers go into a queue the
// driver fires in order, so a run does exactly what the page would do with that seed, without waiting.
function load(seed) {
  const src = `
    const location={search:'?seed=${seed}'};
    const queue=[];
    const setTimeout=(fn,ms)=>{ queue.push({fn,ms}); return queue.length; };
    const clearTimeout=()=>{};
    const render=()=>{};
    const console={error(){},info(){}};
    ${rules}
    ${view}
    ${withStateLine}
    ${mocks}
    function reseed(k){ let a=k; rng=function(){a|=0;a=a+0x6D2B79F5|0;let t=Math.imul(a^a>>>15,1|a);t=t+Math.imul(t^t>>>7,61|t)^t;return((t^t>>>14)>>>0)/4294967296;}; }
    return {
      get S(){ return S; }, set S(v){ S=v; },
      queue, newMatch, press, keyMap, screenHTML, raiseOptions, raiseLabel, botAct, MOCKS, mockState, selfCheck, reseed,
      evalBest, parseCards, handName, shortName,
      get gen(){ return gen; },
    };`;
  return new Function(src)();
}

const RN = {2: '2', 3: '3', 4: '4', 5: '5', 6: '6', 7: '7', 8: '8', 9: '9', 10: '10', 11: 'J', 12: 'Q', 13: 'K', 14: 'A'};
const card = c => RN[c.r] + 'shdc'[c.s];
const cards = cs => cs.map(card).join(' ');

// The board's state in one line, the same fields test_poker.cpp prints from the C++ game.
function digest(P) {
  const S = P.S;
  const [a, b] = S.players;
  const km = P.keyMap();
  const pk = S.picker ? S.picker.i + '/' + S.picker.opts.map(o => o.to + ':' + o.tag).join(',') : '-';
  const res = S.result ? S.result.t + (S.result.amt != null ? ' ' + S.result.amt : '') : '-';
  return [S.phase, 'h' + S.hand, 'd' + S.dealer, a.chips + '/' + b.chips, a.bet + '/' + b.bet, 'pot' + S.pot,
    'cb' + S.currentBet, 'lr' + S.lastRaise, 'st' + S.street, cards(S.board), cards(a.cards), cards(b.cards),
    (a.folded ? 'F' : '') + (b.folded ? 'f' : ''), S.botMove ? S.botMove.t + '@' + S.botMove.street : '-', pk,
    S.foldArm ? 'arm' : '', S.note || '', res, S.matchOver ? 'over' : '',
    km.tabs.map(t => t.c + ':' + t.t).join(',')].join('|');
}

// The screen's HTML from the page's screenHTML, as one normalized line (test_poker.cpp prints the same from View).
function screenLine(P, SUIT_D) {
  const h = P.screenHTML(false);
  const out = [];
  const tabs = [...h.matchAll(/<div class="tab ([^"]*)" style="left:\d+px"><span class="fit" data-max="22">([^<]*)<\/span><\/div>/g)]
    .map(m => m[1].trim().replace(/\s+/g, '.') + ':' + (m[1].includes('empty') ? '' : m[2]));
  out.push('tabs=' + tabs.join(','));
  const chips = [...h.matchAll(/<div class="chips"[^>]*><span class="coin"><\/span><span>(\d+)<\/span><\/div>/g)].map(m => m[1]);
  out.push('chips=' + chips.join(','));
  const cs = [...h.matchAll(/<div class="card([^"]*)" style="left:(\d+)px;top:(\d+)px">(?:<span class="r">([^<]*)<\/span><svg[^>]*><path d="([^"]*)"\/><\/svg>)?<\/div>/g)]
    .map(m => {
      const cls = m[1].trim().split(/\s+/).filter(Boolean);
      let s;
      if (cls.includes('back')) s = 'back';
      else if (cls.includes('slot')) s = cls.includes('comm') ? 'comm' : 'slot';
      else s = m[4] + 'shdc'[SUIT_D.indexOf(m[5])];
      if (cls.includes('win')) s += '+win';
      if (cls.includes('dim')) s += '-dim';
      return s;
    });
  out.push('cards=' + cs.join(','));
  const pot = h.match(/<div class="pot">(.*?)<\/div>/)[1]
    .replace(/<span class="coin"><\/span>/g, '(coin)').replace(/<[^>]+>/g, ' ').replace(/\s+/g, ' ').trim();
  out.push('pot=' + pot);
  for (const side of ['opp', 'me']) {
    const m = h.match(new RegExp('<div class="bubble ' + side + '([^"]*)"><span class="fit" data-max="20">([^<]*)</span>(?:<span class="sub">([^<]*)</span>)?</div>'));
    if (!m) { out.push(side + '=-'); continue; }
    const cls = m[1].trim().split(/\s+/).filter(Boolean).sort().join('.');
    out.push(side + '=' + (cls || 'white') + ':' + m[2].replace(/&amp;/g, '&') + (m[3] ? '/' + m[3] : ''));
  }
  return out.join(';');
}

const cstr = s => '"' + String(s).replace(/\\/g, '\\\\').replace(/"/g, '\\"') + '"';
const out = [];
out.push('// Generated by test/host/poker_reference.js from the Poker prototype page. Do not edit.');

// 1. The mockups: their settings, then the page's keys and screen for each.
{
  const P = load(1);
  const SUIT_D = [];
  {
    const m = P.screenHTML.toString();
  }
  // The suit paths, as the page draws them, to tell the suits apart in its HTML.
  const sp = html.match(/const SUIT_PATHS=\[([\s\S]*?)\];/)[1];
  for (const m of sp.matchAll(/d:'([^']*)'/g)) SUIT_D.push(m[1]);
  out.push('struct RefMock { int n; const char *name; const char *you, *opp, *board; int dealer, hand, chips0, chips1, bet0, bet1, pot,');
  out.push('    current_bet, last_raise, acted0, acted1, folded0, folded1; const char *phase; int to_act, street; const char *bot_move;');
  out.push('    int bot_street, fold_arm, picker, reveal, match_over, showdown; const char *result; int result_amt;');
  out.push('    const char *tabs, *rows, *screen; };');
  out.push('static const RefMock REF_MOCKS[] = {');
  P.MOCKS.forEach(([n, name, o]) => {
    const st = P.mockState(o);
    P.S = st;
    const km = P.keyMap();
    const tabs = km.tabs.map(t => t.c + ':' + t.t).join(',');
    const rows = km.rows.map(r => r.join('/')).join('|');
    const scr = screenLine(P, SUIT_D);
    const bets = o.bets || [0, 0], acted = o.acted || [0, 0], folded = o.folded || [0, 0];
    out.push('    {' + [n, cstr(name), cstr(o.you), cstr(o.opp), cstr(o.board || ''), o.dealer != null ? o.dealer : 0, o.hand || 5,
      o.chips[0], o.chips[1], bets[0], bets[1], o.pot || 0, o.currentBet || 0, o.lastRaise || 20, +!!acted[0], +!!acted[1],
      +!!folded[0], +!!folded[1], cstr(o.phase || 'hero'), o.toAct != null ? o.toAct : 0, st.street,
      cstr(o.botMove ? o.botMove.t : ''), o.botMove ? o.botMove.street : 0, +!!o.foldArm, o.picker != null ? o.picker : -1,
      +!!o.reveal, +!!o.matchOver, +!!o.showdown, cstr(o.result ? o.result.t : ''),
      o.result && o.result.amt != null ? o.result.amt : -1, cstr(tabs), cstr(rows), cstr(scr)].join(', ') + '},');
  });
  out.push('};');
}

// 2. The opponent's decision from each mockup where it acts, for 40 random seeds: the page's botAct, then the
// digest (its move is in the bubble and the bets).
{
  out.push('struct RefDecision { int mock; uint32_t seed; const char *digest; };');
  out.push('static const RefDecision REF_DECISIONS[] = {');
  const P = load(1);
  P.MOCKS.forEach(([n, name, o], i) => {
    if ((o.phase || 'hero') !== 'bot') return;
    for (let seed = 1; seed <= 40; seed++) {
      P.S = JSON.parse(JSON.stringify(P.mockState(o)));
      P.reseed(seed);
      P.botAct();
      out.push('    {' + [n, seed, cstr(digest(P))].join(', ') + '},');
    }
  });
  out.push('};');
}

// 3. Whole matches: a seed, a fixed list of key presses, and the digest after each step. A step is the next key
// while it is your turn or a hand is over, else the page's next timer (the opponent's move, the next street).
{
  out.push('struct RefStep { char key; const char *digest; };');
  out.push('struct RefMatch { uint32_t seed; int steps; const RefStep *step; };');
  const matches = [];
  for (const seed of [1, 2, 3, 7, 11, 42, 99, 123, 2026, 31337]) {
    const P = load(seed);
    // The key list comes from its own generator, so it does not touch the game's random numbers.
    let ka = seed * 7919 + 13;
    const krand = () => { ka = (ka * 1103515245 + 12345) & 0x7fffffff; return ka / 0x80000000; };
    P.newMatch();
    const steps = [];
    let guard = 0;
    while (steps.length < 400 && guard++ < 5000) {
      const S = P.S;
      let key;
      if (S.phase === 'hero' || S.phase === 'over') {
        const x = krand();
        // M short, L short, F short, L long, F long, M long (M long must do nothing)
        key = x < 0.5 ? 'M' : x < 0.68 ? 'L' : x < 0.82 ? 'F' : x < 0.9 ? 'l' : x < 0.96 ? 'f' : 'm';
        const k = key.toUpperCase(), long = key !== k;
        P.press(k, long);
      } else {
        // Fire the next game timer (skip the key flash timers, which only clear the highlight).
        let fired = false;
        while (P.queue.length) {
          const t = P.queue.shift();
          const before = P.S;
          t.fn();
          if (t.ms !== 140) { fired = true; break; }
        }
        if (!fired) throw new Error('stuck: no timer in ' + S.phase);
        key = 'T';
      }
      steps.push([key, digest(P)]);
    }
    const name = 'REF_STEPS_' + seed;
    out.push('static const RefStep ' + name + '[] = {');
    for (const [k, d] of steps) out.push("    {'" + k + "', " + cstr(d) + '},');
    out.push('};');
    matches.push('    {' + seed + ', ' + steps.length + ', ' + name + '},');
  }
  out.push('static const RefMatch REF_MATCHES[] = {');
  out.push(...matches);
  out.push('};');
}

// 4. The page's evaluator self check, so a page change that breaks it shows here first.
{
  const P = load(1);
  const r = P.selfCheck();
  if (r.pass !== r.total) throw new Error('the page\'s own evaluator self check fails: ' + r.fails.join('; '));
  out.push('static const int REF_SELF_CHECK = ' + r.total + ';');
}

fs.writeFileSync(outPath, out.join('\n') + '\n');
console.log('wrote ' + outPath);
