(() => {
  "use strict";
  const $ = (s, el = document) => el.querySelector(s);
  const OUT = 480;
  const WRITE = { "Content-Type": "application/json", "X-Photo-Picker": "1" };
  const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];

  let photos = [];            // [{name, sid, w, h, date, dateSource, v}]
  let byName = new Map();
  let state = { version: 1, photos: {}, pairs: [] };
  let selection = [];         // photo names, in click order
  let filter = "all";
  let batch = "all";          // "all" or a batch name from picks.json (photos[name].batch)
  let saveTimer = null, saving = false, dirty = false, lastSaved = 0;
  let boardInfo = { count: 0, mtime: null };
  const tiles = new Map();    // key -> tile element

  // ------------------------------------------------------------ board corner mask
  // Inset of the visible glass from the side edge, at each distance from the top or bottom (board.md).
  const CORNER = [[0, 95], [4, 54], [8, 42], [16, 29], [24, 20], [32, 14], [48, 6], [64, 2], [80, 0]];
  (function addMask() {
    const p = (x, y) => `${(x / 4.8).toFixed(3)}% ${(y / 4.8).toFixed(3)}%`;
    const pts = [];
    for (const [d, i] of [...CORNER].reverse()) pts.push(p(i, d));            // top left, left edge up to top
    for (const [d, i] of CORNER) pts.push(p(480 - i, d));                      // top right
    for (const [d, i] of [...CORNER].reverse()) pts.push(p(480 - i, 480 - d)); // bottom right
    for (const [d, i] of CORNER) pts.push(p(i, 480 - d));                      // bottom left
    const st = document.createElement("style");
    st.textContent = `body.mask-on .pv{clip-path:polygon(${pts.join(",")})}`;
    document.head.append(st);
  })();

  // ------------------------------------------------------------ crop math (fractions of the oriented original)
  const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
  function defaultCrop(W, H, a) {
    if (W / H > a) { const w = a * H / W; return { x: (1 - w) / 2, y: 0, w, h: 1 }; }
    const h = W / (a * H); return { x: 0, y: (1 - h) / 2, w: 1, h };
  }
  function normCrop(c, W, H, a) {
    const d = defaultCrop(W, H, a);
    if (!c) return { ...d };
    const w = clamp(c.w, 1e-4, d.w), h = w * W / (a * H);
    const cx = c.x + c.w / 2, cy = c.y + c.h / 2;
    return { x: clamp(cx - w / 2, 0, 1 - w), y: clamp(cy - h / 2, 0, 1 - h), w, h };
  }
  const zoomOf = (c, W, H, a) => defaultCrop(W, H, a).w / c.w;
  function zoomCrop(c, W, H, a, z, fx, fy) {
    const d = defaultCrop(W, H, a);
    const w = d.w / z, h = d.h / z;
    if (fx == null) { fx = c.x + c.w / 2; fy = c.y + c.h / 2; }
    const rx = clamp((fx - c.x) / c.w, 0, 1), ry = clamp((fy - c.y) / c.h, 0, 1);
    return { x: clamp(fx - rx * w, 0, 1 - w), y: clamp(fy - ry * h, 0, 1 - h), w, h };
  }
  const maxZoom = (W, H, a, outW) => Math.max(1, Math.min(10, defaultCrop(W, H, a).w * W / (outW * 0.5)));
  const round6 = (c) => c && ({ x: +c.x.toFixed(6), y: +c.y.toFixed(6), w: +c.w.toFixed(6), h: +c.h.toFixed(6) });
  const isDefault = (c, W, H, a) => { const d = defaultCrop(W, H, a); return Math.abs(c.w - d.w) < 1e-6 && Math.abs(c.x - d.x) < 1e-6 && Math.abs(c.y - d.y) < 1e-6; };

  // ------------------------------------------------------------ state helpers
  const entry = (name) => state.photos[name] || (state.photos[name] = { picked: true, crop: null });
  const pairOf = (id) => state.pairs.find((p) => p.id === id);
  const pairsWith = (name) => state.pairs.filter((p) => p.left.photo === name || p.right.photo === name);
  const pairValid = (p) => byName.has(p.left.photo) && byName.has(p.right.photo);
  const thumb = (name, size) => { const ph = byName.get(name); return `/thumb/${size}/${encodeURIComponent(name)}?v=${ph ? ph.v : ""}`; };
  function fmtDate(d) {
    if (!d || d.length !== 8) return "No date";
    return `${MONTHS[+d.slice(4, 6) - 1]} ${+d.slice(6, 8)}, ${d.slice(0, 4)}`;
  }
  function items() {
    const out = [];
    for (const ph of photos) {
      const e = entry(ph.name);
      out.push({ type: "photo", key: ph.name, date: ph.date, picked: e.picked, batches: [e.batch || ""], sort: ph.date + " " + ph.name });
    }
    for (const p of state.pairs) {
      if (!pairValid(p)) continue;
      const a = byName.get(p.left.photo), b = byName.get(p.right.photo);
      const date = a.date < b.date ? a.date : b.date;
      const first = a.date + a.name < b.date + b.name ? a.name : b.name;
      const batches = [entry(a.name).batch || "", entry(b.name).batch || ""];
      out.push({ type: "pair", key: p.id, date, picked: p.picked, batches, sort: date + " " + first + " " });
    }
    out.sort((x, y) => (x.sort < y.sort ? -1 : x.sort > y.sort ? 1 : 0));
    return out;
  }
  const inBatch = (it) => batch === "all" || it.batches.includes(batch);
  const visible = (it) => inBatch(it) && (filter === "all" || (filter === "picked" && it.picked) || (filter === "skipped" && !it.picked) || (filter === "pairs" && it.type === "pair"));

  // ------------------------------------------------------------ previews
  // parts: [{name, crop}] each shown as a part of the square (1 part: 1:1, 2 parts: 1:2 each)
  function placeImg(img, c) {
    img.style.width = `${100 / c.w}%`;
    img.style.height = `${100 / c.h}%`;
    img.style.left = `${-100 * c.x / c.w}%`;
    img.style.top = `${-100 * c.y / c.h}%`;
  }
  function renderPreview(pv, parts, sizeHint) {
    const a = parts.length === 1 ? 1 : 0.5;
    while (pv.children.length > parts.length) pv.lastChild.remove();
    parts.forEach((part, i) => {
      let el = pv.children[i];
      if (!el) { el = document.createElement("div"); el.className = "pv-part"; el.append(new Image()); pv.append(el); }
      const img = el.firstChild;
      const ph = byName.get(part.name);
      if (!ph) return;
      const c = normCrop(part.crop, ph.w, ph.h, a);
      const size = sizeHint === "lg" || zoomOf(c, ph.w, ph.h, a) > 1.7 ? "lg" : "sm";
      const src = thumb(part.name, size);
      if (img.dataset.src !== src) { img.dataset.src = src; img.decoding = "async"; img.alt = ""; img.src = src; }
      placeImg(img, c);
    });
  }
  function partsOf(it) {
    if (it.type === "photo") return [{ name: it.key, crop: entry(it.key).crop }];
    const p = pairOf(it.key);
    return [{ name: p.left.photo, crop: p.left.crop }, { name: p.right.photo, crop: p.right.crop }];
  }

  // ------------------------------------------------------------ grid
  const plural = (n, one, many) => `${n} ${n === 1 ? one : many}`;
  function icon(id) { return `<svg class="ui-icon"><use href="#${id}"/></svg>`; }
  function makeTile(it) {
    const el = document.createElement("div");
    el.className = "pp-tile";
    el.dataset.key = it.key;
    el.dataset.type = it.type;
    el.innerHTML = `<button class="pp-tile-btn" type="button"><div class="pv"></div></button>
      <button class="pp-pick" type="button">${icon("i-check")}</button>
      ${it.type === "photo" ? `<button class="pp-sel" type="button" aria-label="Select for a pair">${icon("i-check")}</button>` : ""}
      <div class="pp-tile-foot"><span class="pp-date"></span><span class="pp-name"></span></div>`;
    const btn = el.querySelector(".pp-tile-btn");
    let suppressClick = false;
    btn.addEventListener("click", (e) => {
      if (suppressClick) { suppressClick = false; e.preventDefault(); return; }
      openEditor(it.type, it.key);
    });
    attachTileDrag(el, btn, it, () => { suppressClick = true; setTimeout(() => { suppressClick = false; }, 0); });
    el.querySelector(".pp-pick").addEventListener("click", (e) => { e.stopPropagation(); togglePick(it.type, it.key); });
    const sel = el.querySelector(".pp-sel");
    if (sel) sel.addEventListener("click", (e) => { e.stopPropagation(); toggleSelect(it.key); });
    return el;
  }
  // Drag the image inside a tile to move its crop there. Mouse and pen drag at once; touch needs a
  // short hold first, so a quick swipe still scrolls the page. A click with no movement opens the editor.
  function attachTileDrag(el, btn, it, onDragged) {
    let d = null;
    const HOLD_MS = 280, SLOP = 4, TOUCH_SCROLL = 8;
    const end = (commit) => {
      if (!d) return;
      clearTimeout(d.timer);
      if (d.moving) {
        onDragged();
        if (commit) { dirty = true; scheduleSave(); }
      }
      el.classList.remove("is-dragging", "is-armed");
      d = null;
    };
    btn.addEventListener("pointerdown", (e) => {
      if ((e.button !== 0 && !(e.button === 2 && e.pointerType !== "touch")) || d) return;
      const r = btn.querySelector(".pv").getBoundingClientRect();
      const refs = partRefs(it.type, it.key);
      if (!refs.length) return;
      const idx = refs.length === 2 && e.clientX - r.left >= r.width / 2 ? 1 : 0;
      d = { id: e.pointerId, x0: e.clientX, y0: e.clientY, r, ref: refs[idx], n: refs.length,
            zoom: e.button === 2, touch: e.pointerType === "touch", armed: e.pointerType !== "touch", moving: false, timer: null };
      if (d.touch) d.timer = setTimeout(() => { if (d) { d.armed = true; el.classList.add("is-armed"); } }, HOLD_MS);
    });
    btn.addEventListener("pointermove", (e) => {
      if (!d || e.pointerId !== d.id) return;
      const dx = e.clientX - d.x0, dy = e.clientY - d.y0, dist = Math.hypot(dx, dy);
      if (!d.moving) {
        if (!d.armed) { if (dist > TOUCH_SCROLL) end(false); return; }
        if (dist < SLOP) return;
        d.moving = true;
        const ph = byName.get(d.ref.name);
        d.ph = ph; d.a = d.n === 1 ? 1 : 0.5;
        d.start = normCrop(d.ref.get(), ph.w, ph.h, d.a);
        d.y0 = e.clientY;
        try { btn.setPointerCapture(e.pointerId); } catch (_) {}
        el.classList.add("is-dragging");
      }
      const { ph, a, start } = d;
      if (d.zoom) {
        const outW = d.n === 1 ? OUT : OUT / 2;
        const z = clamp(zoomOf(start, ph.w, ph.h, a) * Math.exp(-(e.clientY - d.y0) * 0.008), 1, maxZoom(ph.w, ph.h, a, outW));
        const zc = normCrop(zoomCrop(start, ph.w, ph.h, a, z), ph.w, ph.h, a);
        d.ref.set(isDefault(zc, ph.w, ph.h, a) ? null : round6(zc));
        const cz = items().find((x) => x.key === it.key);
        if (cz) updateTile(el, cz);
        e.preventDefault();
        return;
      }
      const pw = d.r.width / d.n, phh = d.r.height;
      // the image follows the pointer, so the crop moves the other way
      let c = normCrop({ ...start, x: start.x - dx / pw * start.w, y: start.y - dy / phh * start.h }, ph.w, ph.h, a);
      d.ref.set(isDefault(c, ph.w, ph.h, a) ? null : round6(c));
      const cur = items().find((x) => x.key === it.key);
      if (cur) updateTile(el, cur);
      e.preventDefault();
    });
    btn.addEventListener("pointerup", (e) => { if (d && e.pointerId === d.id) end(true); });
    btn.addEventListener("pointercancel", (e) => { if (d && e.pointerId === d.id) end(true); });
    btn.addEventListener("touchmove", (e) => { if (d && d.armed) e.preventDefault(); }, { passive: false });
    btn.addEventListener("contextmenu", (e) => e.preventDefault());
    btn.addEventListener("dragstart", (e) => e.preventDefault());
  }
  function updateTile(el, it) {
    const picked = it.picked;
    el.classList.toggle("is-picked", picked);
    el.classList.toggle("is-skipped", !picked);
    el.classList.toggle("is-selected", it.type === "photo" && selection.includes(it.key));
    const pick = el.querySelector(".pp-pick");
    pick.innerHTML = icon(picked ? "i-check" : "i-off");
    pick.title = picked ? "On the board. Click to skip it." : "Skipped. Click to put it on the board.";
    pick.setAttribute("aria-label", pick.title);
    pick.setAttribute("aria-pressed", String(picked));
    renderPreview(el.querySelector(".pv"), partsOf(it));
    const foot = el.querySelector(".pp-tile-foot");
    foot.querySelector(".pp-date").textContent = fmtDate(it.date);
    let name, badge = "";
    if (it.type === "pair") {
      const p = pairOf(it.key);
      name = `${p.left.photo} + ${p.right.photo}`;
      badge = `<span class="ui-badge" data-tone="accent">Pair</span>`;
    } else {
      name = it.key;
      if (pairsWith(it.key).length) badge = `<span class="ui-badge" data-tone="idle">In pair</span>`;
    }
    const nm = foot.querySelector(".pp-name");
    nm.textContent = name; nm.title = name;
    const old = foot.querySelector(".ui-badge");
    if (old) old.remove();
    if (badge) foot.insertAdjacentHTML("beforeend", badge);
    const ph = it.type === "photo" ? byName.get(it.key) : null;
    foot.querySelector(".pp-date").title = ph ? `Date from ${ph.dateSource}` : "Earlier date of the two";
    el.querySelector(".pp-tile-btn").setAttribute("aria-label", `Crop ${name}`);
    el.querySelector(".pp-tile-btn").title = it.type === "pair" ? "Drag a half to move its crop, click to open the editor" : "Drag to move the crop, click to open the editor";
  }
  function renderGrid() {
    const grid = $("#grid");
    renderBatches();
    const all = items();
    const seen = new Set();
    let n = 0;
    const frag = [];
    for (const it of all) {
      seen.add(it.key);
      let el = tiles.get(it.key);
      if (!el || el.dataset.type !== it.type) { el = makeTile(it); tiles.set(it.key, el); }
      updateTile(el, it);
      if (visible(it)) { frag.push(el); n++; }
    }
    for (const [k, el] of tiles) if (!seen.has(k)) { el.remove(); tiles.delete(k); }
    // keep DOM order equal to frag without re-adding unchanged nodes
    let cur = grid.firstElementChild;
    for (const el of frag) {
      if (cur === el) { cur = cur.nextElementSibling; continue; }
      grid.insertBefore(el, cur);
    }
    while (cur) { const next = cur.nextElementSibling; cur.remove(); cur = next; }
    grid.classList.toggle("has-sel", selection.length > 0);
    $("#empty").hidden = n > 0;
    renderStats(all);
    renderSelbar();
  }
  function renderStats(all) {
    const solos = all.filter((i) => i.type === "photo"), pairs = all.filter((i) => i.type === "pair");
    const pickedSolo = solos.filter((i) => i.picked).length, pickedPairs = pairs.filter((i) => i.picked).length;
    $("#st-board").textContent = pickedSolo + pickedPairs;
    $("#st-board-meta").textContent = `${plural(pickedSolo, "photo", "photos")}, ${plural(pickedPairs, "pair", "pairs")}`;
    $("#st-picked").textContent = pickedSolo;
    $("#st-picked-meta").textContent = `of ${solos.length} photos`;
    $("#st-skipped").textContent = solos.length - pickedSolo;
    const inPairs = solos.filter((i) => !i.picked && pairsWith(i.key).length).length;
    $("#st-skipped-meta").textContent = inPairs ? `${inPairs} of them in pairs` : "not on the board";
    $("#st-pairs").textContent = pairs.length;
    $("#st-pairs-meta").textContent = pairs.length ? `${pickedPairs} on the board` : "tick two photos";
    const scoped = all.filter(inBatch);
    const scopedPicked = scoped.filter((i) => i.picked).length;
    const counts = { all: scoped.length, picked: scopedPicked, skipped: scoped.length - scopedPicked, pairs: scoped.filter((i) => i.type === "pair").length };
    document.querySelectorAll("[data-count]").forEach((el) => { el.textContent = counts[el.dataset.count]; });
  }
  // The Batch list: All, then each batch name in picks.json (newest first) with its photo count.
  function renderBatches() {
    const sel = $("#batch");
    const n = new Map();
    for (const ph of photos) { const b = entry(ph.name).batch; if (b) n.set(b, (n.get(b) || 0) + 1); }
    const names = [...n.keys()].sort().reverse();
    if (batch !== "all" && !n.has(batch)) batch = "all";
    const want = ["all", ...names].map((b) => `${b}|${b === "all" ? photos.length : n.get(b)}`).join(",");
    if (sel.dataset.opts !== want) {
      sel.dataset.opts = want;
      sel.replaceChildren(...["all", ...names].map((b) => {
        const o = document.createElement("option");
        o.value = b;
        o.textContent = b === "all" ? "All" : `${b} (${n.get(b)})`;
        return o;
      }));
    }
    sel.value = batch;
    sel.closest(".pp-batch").hidden = names.length === 0;
  }
  function renderSelbar() {
    const bar = $("#selbar");
    bar.hidden = selection.length === 0;
    const btn = $("#make-pair");
    if (selection.length === 1) $("#sel-text").textContent = "1 selected, tick one more for a pair";
    else if (selection.length === 2) $("#sel-text").textContent = "2 selected";
    else $("#sel-text").textContent = `${selection.length} selected, a pair takes exactly two`;
    btn.disabled = selection.length !== 2;
  }

  // ------------------------------------------------------------ actions
  function togglePick(type, key) {
    if (type === "photo") { const e = entry(key); e.picked = !e.picked; }
    else { const p = pairOf(key); p.picked = !p.picked; }
    changed();
  }
  function toggleSelect(name) {
    const i = selection.indexOf(name);
    if (i >= 0) selection.splice(i, 1); else selection.push(name);
    renderGrid();
  }
  function makePair(a, b) {
    const pa = byName.get(a), pb = byName.get(b);
    const id = `pair_${pa.sid}_${pb.sid}`;
    if (pairOf(id) || pairOf(`pair_${pb.sid}_${pa.sid}`)) { toast("These two are already a pair", "", "warn"); return null; }
    state.pairs.push({
      id, picked: true,
      left: { photo: a, crop: null }, right: { photo: b, crop: null },
      soloBefore: { [a]: entry(a).picked, [b]: entry(b).picked },
    });
    entry(a).picked = false; entry(b).picked = false;   // a paired photo shows on its own only if picked again
    selection = [];
    changed();
    return id;
  }
  function splitPair(id) {
    const p = pairOf(id);
    if (!p) return;
    state.pairs = state.pairs.filter((x) => x.id !== id);
    for (const name of [p.left.photo, p.right.photo]) {
      if (p.soloBefore && name in p.soloBefore && !pairsWith(name).length) entry(name).picked = p.soloBefore[name];
    }
    changed();
  }

  // ------------------------------------------------------------ saving
  function changed() { dirty = true; renderGrid(); scheduleSave(); }
  function scheduleSave() {
    clearTimeout(saveTimer);
    setSave("Saving", "idle");
    saveTimer = setTimeout(save, 300);
  }
  async function save() {
    clearTimeout(saveTimer); saveTimer = null;
    if (saving) { saveTimer = setTimeout(save, 200); return; }
    saving = true; dirty = false;
    try {
      const r = await fetch("/api/state", { method: "PUT", headers: WRITE, body: JSON.stringify(state) });
      if (!r.ok) throw new Error((await r.json().catch(() => ({}))).error || r.status);
      lastSaved = Date.now();
      setSave("Saved", "good");
    } catch (e) {
      dirty = true;
      setSave(`Save failed: ${e.message}`, "bad");
    } finally { saving = false; }
  }
  async function flush() { if (saveTimer || dirty) await save(); while (saving) await new Promise((r) => setTimeout(r, 50)); }
  function setSave(text, tone) { const el = $("#save-state"); el.textContent = text; el.dataset.tone = tone; }
  window.addEventListener("pagehide", () => {
    if (saveTimer || dirty) fetch("/api/state", { method: "PUT", headers: WRITE, body: JSON.stringify(state), keepalive: true });
  });

  // ------------------------------------------------------------ export
  async function doExport() {
    const btn = $("#export");
    btn.disabled = true;
    btn.innerHTML = `<svg class="ui-icon ui-spin"><use href="#i-loader"/></svg>Exporting`;
    try {
      await flush();
      const r = await fetch("/api/export", { method: "POST", headers: WRITE, body: JSON.stringify({ state }) });
      const res = await r.json();
      if (!r.ok) throw new Error(res.error || r.status);
      boardInfo = res.board || boardInfo;
      renderBoardInfo();
      const errs = res.errors && res.errors.length ? `, ${res.errors.length} failed` : "";
      toast(`Exported ${plural(res.count, "image", "images")}`, `${plural(res.photos, "photo", "photos")} and ${plural(res.pairs, "pair", "pairs")} to ${res.dir}${errs} (${res.seconds} s)`, errs ? "warn" : "good");
    } catch (e) {
      toast("Export failed", e.message, "bad");
    } finally {
      btn.disabled = false;
      btn.innerHTML = `${icon("i-download")}Export`;
    }
  }
  function renderBoardInfo() {
    const b = $("#export");
    b.title = boardInfo.mtime ? `The last export has ${boardInfo.count} images, from ${new Date(boardInfo.mtime * 1000).toLocaleString()}` : "Nothing exported yet";
  }
  function toast(title, text, tone = "info") {
    const t = document.createElement("div");
    t.className = "ui-toast"; t.dataset.tone = tone;
    t.innerHTML = `${icon(tone === "bad" || tone === "warn" ? "i-alert" : "i-check")}<div><span class="ui-toast-title"></span><span class="ui-muted"></span></div>`;
    t.querySelector(".ui-toast-title").textContent = title;
    t.querySelector(".ui-muted").textContent = text;
    $("#toasts").append(t);
    setTimeout(() => t.remove(), tone === "bad" ? 9000 : 5000);
  }

  // ------------------------------------------------------------ upload to the board
  // The server runs the export, finds the board's USB port, sends new and changed photos and lists the
  // card's photos that are not in the export. Removing those is a second step with its own confirm.
  const RUNNING = ["starting", "exporting", "connecting", "listing", "uploading", "removing"];
  let upTimer = null, upExtra = [], upKind = "upload";
  const upOpen = () => !$("#up").hidden;
  function openUpload() { $("#up").hidden = false; $("#up-confirm").hidden = true; }
  function closeUpload() { $("#up").hidden = true; $("#upload").focus({ preventScroll: true }); }
  async function startUpload() {
    openUpload();
    renderUpload({ kind: "upload", phase: "starting" });
    try {
      await flush();
      const r = await fetch("/api/upload", { method: "POST", headers: WRITE, body: JSON.stringify({ state }) });
      const res = await r.json().catch(() => ({}));
      if (!r.ok && r.status !== 409) throw new Error(res.error || r.status);
    } catch (e) {
      renderUpload({ kind: "upload", phase: "error", message: `Could not start the upload: ${e.message}` });
      return;
    }
    pollUpload();
  }
  async function startRemove() {
    const names = upExtra.slice();
    $("#up-confirm").hidden = true;
    renderUpload({ kind: "remove", phase: "starting" });
    try {
      const r = await fetch("/api/remove", { method: "POST", headers: WRITE, body: JSON.stringify({ names }) });
      const res = await r.json().catch(() => ({}));
      if (!r.ok) throw new Error(res.error || r.status);
    } catch (e) {
      renderUpload({ kind: "remove", phase: "error", message: `Could not start the removal: ${e.message}` });
      return;
    }
    pollUpload();
  }
  async function pollUpload() {
    clearTimeout(upTimer);
    let st;
    try { st = await (await fetch("/api/upload")).json(); }
    catch (e) { st = { kind: upKind, phase: "error", message: "Lost the connection to the Photo picker. Is it still running?" }; }
    renderUpload(st);
    if (RUNNING.includes(st.phase)) upTimer = setTimeout(pollUpload, 400);
    else if (st.kind === "upload") load(false).catch(() => {});
  }
  const kb = (n) => (n >= 1048576 ? `${(n / 1048576).toFixed(1)} MB` : `${Math.max(1, Math.round(n / 1024))} KB`);
  function listInto(ul, rows) {
    ul.replaceChildren(...rows.map(([a, b]) => {
      const li = document.createElement("li");
      const x = document.createElement("span"); x.textContent = a;
      const y = document.createElement("span"); y.textContent = b;
      li.append(x, y); return li;
    }));
    ul.hidden = rows.length === 0;
  }
  function renderUpload(st) {
    upKind = st.kind || "upload";
    const removing = upKind === "remove";
    const running = RUNNING.includes(st.phase);
    const total = st.total || 0, done = st.done || 0;
    let msg, tone = running ? "info" : st.phase === "error" ? "bad" : "good";
    if (st.phase === "error") msg = st.message || "Something went wrong";
    else if (st.phase === "starting") msg = removing ? "Starting the removal" : "Saving your picks";
    else if (st.phase === "exporting") msg = "Exporting the board photos";
    else if (st.phase === "connecting") msg = "Looking for the board";
    else if (st.phase === "listing") msg = "Reading the photos on the board";
    else if (st.phase === "uploading") msg = total ? `Sending photo ${Math.min(done + 1, total)} of ${total}` : "Comparing with the board";
    else if (st.phase === "removing") msg = total ? `Removing photo ${Math.min(done + 1, total)} of ${total}` : "Removing";
    else if (st.phase === "done" && removing) msg = `Removed ${plural((st.removed || []).length, "photo", "photos")} from the board`;
    else if (st.phase === "done") msg = total ? `Sent ${plural((st.uploaded || []).length, "photo", "photos")} to the board` : "The board is up to date";
    else msg = "";
    if (st.phase === "done" && (st.failed || []).length) tone = "bad";
    $("#up").dataset.tone = tone;
    $("#up-title").textContent = removing ? "Remove from the board" : "Upload to board";
    $("#up-icon").innerHTML = `<use href="#${st.phase === "error" ? "i-alert" : st.phase === "done" ? "i-check" : "i-usb"}"/>`;
    const m = $("#up-msg"); m.textContent = msg; m.dataset.tone = tone;
    const prog = $("#up-progress");
    prog.hidden = !running;
    const counted = (st.phase === "uploading" || st.phase === "removing") && total > 0;
    prog.classList.toggle("is-indeterminate", running && !counted);
    $("#up-bar").style.width = counted ? `${Math.round(100 * done / total)}%` : "";
    const detail = [];
    if (!removing && st.new != null && st.phase !== "error") {
      detail.push(`${plural(st.new, "new photo", "new photos")}, ${st.changed} changed, ${st.same} already on the board.`);
    }
    if (running && st.current) detail.push(st.current);
    if (st.phase === "done" && !removing && (st.other || []).length) detail.push(`${plural(st.other.length, "other file", "other files")} in the card's pictures folder ${st.other.length === 1 ? "was" : "were"} left alone.`);
    if ((st.exportErrors || []).length) detail.push(`${plural(st.exportErrors.length, "photo", "photos")} could not be exported.`);
    if (st.phase === "error" && st.code === "no-board") detail.push("Nothing was sent. Your picks are saved.");
    $("#up-detail").textContent = detail.join(" ");
    listInto($("#up-failed"), (st.failed || []).map((f) => [f.name, f.error]));
    // photos on the card that are not in the export (only after an upload)
    if (!removing && st.phase === "done") upExtra = (st.extra || []).map((e) => e.name);
    if (removing && st.phase === "done") upExtra = upExtra.filter((n) => !(st.removed || []).includes(n));
    const showExtra = st.phase === "done" && upExtra.length > 0;
    $("#up-extra").hidden = !showExtra;
    if (showExtra) {
      const sizes = new Map((st.extra || []).map((e) => [e.name, e.size]));
      $("#up-extra-title").textContent = `${plural(upExtra.length, "photo is", "photos are")} on the board but not in your export:`;
      listInto($("#up-extra-list"), upExtra.map((n) => [n, sizes.has(n) ? kb(sizes.get(n)) : ""]));
      $("#up-remove").innerHTML = `${icon("i-trash")}Remove ${upExtra.length === 1 ? "this" : "these"} from the board`;
    }
    $("#up-extra-actions").hidden = !$("#up-confirm").hidden;
    $("#up-again").hidden = !(st.phase === "error");
    $("#up-done").textContent = running ? "Hide" : "Close";
  }
  $("#up-close").addEventListener("click", closeUpload);
  $("#up-done").addEventListener("click", closeUpload);
  $("#up-again").addEventListener("click", startUpload);
  $("#up").addEventListener("pointerdown", (e) => { if (e.target.id === "up") closeUpload(); });
  $("#up-remove").addEventListener("click", () => {
    const n = upExtra.length;
    $("#up-confirm-text").textContent = `Remove ${plural(n, "photo", "photos")} from the board's SD card? ${n === 1 ? "It is" : "They are"} deleted from the card only; nothing on this computer changes.`;
    $("#up-confirm-yes").textContent = `Remove ${plural(n, "photo", "photos")}`;
    $("#up-confirm").hidden = false;
    $("#up-extra-actions").hidden = true;
    $("#up-confirm-no").focus();
  });
  $("#up-confirm-no").addEventListener("click", () => { $("#up-confirm").hidden = true; $("#up-extra-actions").hidden = false; });
  $("#up-confirm-yes").addEventListener("click", startRemove);

  // ------------------------------------------------------------ editor
  let ed = null; // {type, key}
  // the crop slots of a photo (one) or a pair (two), each with a getter and a setter
  function partRefs(type, key) {
    // look the entry up on every call: a reload can replace `state` while a tile or the editor is in use
    if (type === "photo") {
      return [{ name: key, get: () => entry(key).crop, set: (c) => { entry(key).crop = c; }, label: "" }];
    }
    const p = pairOf(key);
    if (!p) return [];
    const side = (s) => ({
      name: p[s].photo, label: s === "left" ? "Left half" : "Right half",
      get: () => { const q = pairOf(key); return q ? q[s].crop : null; },
      set: (c) => { const q = pairOf(key); if (q) q[s].crop = c; },
    });
    return [side("left"), side("right")];
  }
  const editorParts = () => partRefs(ed.type, ed.key);
  function openEditor(type, key) {
    if (type === "pair" && !pairOf(key)) return;
    ed = { type, key };
    $("#editor").hidden = false;
    document.body.style.overflow = "hidden";
    buildEditor();
    $("#ed-close").focus({ preventScroll: true });
  }
  function closeEditor() {
    if (!ed) return;
    const key = ed.key;
    ed = null;
    $("#editor").hidden = true;
    document.body.style.overflow = "";
    const t = tiles.get(key);
    if (t) t.querySelector(".pp-tile-btn").focus({ preventScroll: false });
  }
  function navEditor(step) {
    const list = items().filter(visible);
    const i = list.findIndex((it) => it.key === ed.key);
    const next = list[(i + step + list.length) % list.length];
    if (next) { ed = { type: next.type, key: next.key }; buildEditor(); }
  }
  function buildEditor() {
    const parts = editorParts();
    const a = parts.length === 1 ? 1 : 0.5;
    const outW = parts.length === 1 ? OUT : OUT / 2;
    if (ed.type === "photo") {
      const ph = byName.get(ed.key);
      $("#ed-title").textContent = fmtDate(ph.date);
      $("#ed-sub").textContent = `${ph.name}, ${ph.w}x${ph.h}, date from ${ph.dateSource}`;
    } else {
      const p = pairOf(ed.key);
      const da = byName.get(p.left.photo).date, db = byName.get(p.right.photo).date;
      $("#ed-title").textContent = `Pair, ${fmtDate(da < db ? da : db)}`;
      $("#ed-sub").textContent = `${p.left.photo} + ${p.right.photo}`;
    }
    const stages = $("#ed-stages");
    stages.innerHTML = "";
    const refreshers = [];
    parts.forEach((part) => {
      const ph = byName.get(part.name);
      const col = document.createElement("div");
      col.className = "pp-stage-col";
      col.innerHTML = `${part.label ? `<span class="pp-stage-label">${part.label}</span>` : ""}
        <div class="pp-stage"><img alt=""><div class="pp-dim"></div><div class="pp-crop"></div></div>
        <div class="pp-zoom"><span>Zoom</span><input type="range" min="1" step="0.01" aria-label="Zoom ${part.label || ""}">
          <span class="pp-res"></span>
          <button class="ui-btn ui-ghost ui-sm" type="button" title="Reset this crop">${icon("i-reset")}Reset</button></div>`;
      stages.append(col);
      const stage = col.querySelector(".pp-stage"), img = stage.querySelector("img"), box = stage.querySelector(".pp-crop"), dim = stage.querySelector(".pp-dim");
      const range = col.querySelector("input"), res = col.querySelector(".pp-res");
      img.src = thumb(part.name, "lg");
      const mz = maxZoom(ph.w, ph.h, a, outW);
      range.max = mz.toFixed(2);
      const sizeImg = () => {
        const maxH = Math.max(220, window.innerHeight - 250);
        img.style.maxHeight = `${maxH}px`;
      };
      sizeImg();
      const cur = () => normCrop(part.get(), ph.w, ph.h, a);
      const apply = (c, save = true) => {
        c = normCrop(c, ph.w, ph.h, a);
        part.set(isDefault(c, ph.w, ph.h, a) ? null : round6(c));
        if (save) { dirty = true; scheduleSave(); }
        refresh();
      };
      const refresh = () => {
        const c = cur();
        box.style.left = `${c.x * 100}%`; box.style.top = `${c.y * 100}%`;
        box.style.width = `${c.w * 100}%`; box.style.height = `${c.h * 100}%`;
        const L = c.x * 100, T = c.y * 100, R = (c.x + c.w) * 100, B = (c.y + c.h) * 100;
        dim.style.clipPath = `polygon(evenodd, 0 0, 100% 0, 100% 100%, 0 100%, 0 0, ${L}% ${T}%, ${R}% ${T}%, ${R}% ${B}%, ${L}% ${B}%, ${L}% ${T}%)`;
        const z = zoomOf(c, ph.w, ph.h, a);
        if (document.activeElement !== range) range.value = z.toFixed(2);
        const px = Math.round(c.w * ph.w);
        res.textContent = `${px} px`;
        res.dataset.tone = px < outW ? "warn" : "";
        res.title = px < outW ? `The crop is ${px} px wide, smaller than the ${outW} px it fills, so it will look soft` : `The crop is ${px} px wide and is scaled to ${outW} px`;
        renderEditorPreview();
      };
      refreshers.push(refresh);
      range.addEventListener("input", () => apply(zoomCrop(cur(), ph.w, ph.h, a, +range.value)));
      col.querySelector(".ui-btn").addEventListener("click", () => apply(null));
      // drag and pinch
      const ptrs = new Map();
      let start = null;
      const frac = (e) => { const r = img.getBoundingClientRect(); return { fx: (e.clientX - r.left) / r.width, fy: (e.clientY - r.top) / r.height, r }; };
      stage.addEventListener("pointerdown", (e) => {
        stage.setPointerCapture(e.pointerId);
        ptrs.set(e.pointerId, { x: e.clientX, y: e.clientY });
        start = { crop: cur(), ptrs: new Map([...ptrs].map(([k, v]) => [k, { ...v }])) };
        if (ptrs.size === 2) { const [p1, p2] = [...ptrs.values()]; start.dist = Math.hypot(p1.x - p2.x, p1.y - p2.y); start.zoom = zoomOf(start.crop, ph.w, ph.h, a); }
        stage.classList.add("dragging");
        e.preventDefault();
      });
      stage.addEventListener("pointermove", (e) => {
        if (!ptrs.has(e.pointerId) || !start) return;
        ptrs.set(e.pointerId, { x: e.clientX, y: e.clientY });
        const r = img.getBoundingClientRect();
        if (ptrs.size >= 2 && start.dist) {
          const [p1, p2] = [...ptrs.values()];
          const z = clamp(start.zoom * Math.hypot(p1.x - p2.x, p1.y - p2.y) / start.dist, 1, mz);
          const mid = { clientX: (p1.x + p2.x) / 2, clientY: (p1.y + p2.y) / 2 };
          const f = frac(mid);
          apply(zoomCrop(start.crop, ph.w, ph.h, a, z, f.fx, f.fy));
        } else if (ptrs.size === 1) {
          const s = start.ptrs.get(e.pointerId);
          if (!s) return;
          const c = start.crop;
          apply({ ...c, x: c.x + (e.clientX - s.x) / r.width, y: c.y + (e.clientY - s.y) / r.height });
        }
      });
      const end = (e) => {
        ptrs.delete(e.pointerId);
        start = ptrs.size ? { crop: cur(), ptrs: new Map([...ptrs].map(([k, v]) => [k, { ...v }])) } : null;
        if (!ptrs.size) stage.classList.remove("dragging");
      };
      stage.addEventListener("pointerup", end);
      stage.addEventListener("pointercancel", end);
      stage.addEventListener("wheel", (e) => {
        e.preventDefault();
        const c = cur();
        const k = e.ctrlKey ? 0.01 : 0.0015;
        const z = clamp(zoomOf(c, ph.w, ph.h, a) * Math.exp(-e.deltaY * k), 1, mz);
        const f = frac(e);
        apply(zoomCrop(c, ph.w, ph.h, a, z, f.fx, f.fy));
      }, { passive: false });
      img.addEventListener("load", refresh);
      refresh();
    });
    ed.refresh = () => refreshers.forEach((f) => f());
    buildEditorActions();
    renderEditorPreview();
  }
  function renderEditorPreview() {
    if (!ed) return;
    const parts = editorParts().map((p) => ({ name: p.name, crop: p.get() }));
    renderPreview($("#ed-preview"), parts, "lg");
    const it = items().find((i) => i.key === ed.key);
    if (it) { const t = tiles.get(it.key); if (t) updateTile(t, it); }
  }
  function buildEditorActions() {
    const box = $("#ed-actions");
    box.innerHTML = "";
    const add = (html, fn, cls = "ui-btn") => {
      const b = document.createElement("button");
      b.type = "button"; b.className = cls; b.innerHTML = html;
      b.addEventListener("click", fn); box.append(b); return b;
    };
    const isPhoto = ed.type === "photo";
    const picked = isPhoto ? entry(ed.key).picked : pairOf(ed.key).picked;
    const pickBtn = add(picked ? `${icon("i-check")}On the board` : `${icon("i-off")}Skipped`, () => {
      togglePick(ed.type, ed.key); buildEditorActions();
    }, `ui-btn ${picked ? "ui-primary" : ""}`);
    pickBtn.title = picked ? "Click to skip it" : "Click to put it on the board";
    pickBtn.setAttribute("aria-pressed", String(picked));
    pickBtn.id = "ed-pick";
    if (isPhoto) {
      for (const p of pairsWith(ed.key)) {
        const other = p.left.photo === ed.key ? p.right.photo : p.left.photo;
        add(`${icon("i-pair")}Open its pair with ${other}`, () => { ed = { type: "pair", key: p.id }; buildEditor(); }, "ui-btn ui-ghost");
      }
    } else {
      add(`${icon("i-swap")}Swap sides`, () => {
        const p = pairOf(ed.key); [p.left, p.right] = [p.right, p.left]; changed(); buildEditor();
      }, "ui-btn");
      for (const side of ["left", "right"]) {
        const name = pairOf(ed.key)[side].photo;
        add(`${icon("i-right")}Open ${name}`, () => { ed = { type: "photo", key: name }; buildEditor(); }, "ui-btn ui-ghost");
      }
      const split = add(`${icon("i-split")}Split pair`, () => {
        if (split.dataset.armed !== "1") {
          split.dataset.armed = "1"; split.innerHTML = `${icon("i-split")}Click again to split`;
          setTimeout(() => { if (split.isConnected) { split.dataset.armed = ""; split.innerHTML = `${icon("i-split")}Split pair`; } }, 4000);
          return;
        }
        const p = pairOf(ed.key);
        const first = p.left.photo;
        splitPair(ed.key);
        ed = { type: "photo", key: first }; buildEditor();
        toast("Pair split", "Both photos are back on their own", "info");
      }, "ui-btn ui-danger pp-confirm");
      split.id = "ed-split";
    }
  }
  document.addEventListener("keydown", (e) => {
    if (upOpen()) {
      if (e.key === "Escape") { e.preventDefault(); if (!$("#up-confirm").hidden) $("#up-confirm-no").click(); else closeUpload(); }
      return;
    }
    if (!ed) {
      if (e.key === "Escape" && selection.length) { selection = []; renderGrid(); }
      return;
    }
    if (e.target && e.target.matches && e.target.matches("input[type=range]") && (e.key === "ArrowLeft" || e.key === "ArrowRight")) return;
    if (e.key === "Escape") { e.preventDefault(); closeEditor(); }
    else if (e.key === "ArrowLeft") { e.preventDefault(); navEditor(-1); }
    else if (e.key === "ArrowRight") { e.preventDefault(); navEditor(1); }
  });
  $("#editor").addEventListener("pointerdown", (e) => { if (e.target.id === "editor") closeEditor(); });
  $("#ed-close").addEventListener("click", closeEditor);
  $("#ed-prev").addEventListener("click", () => navEditor(-1));
  $("#ed-next").addEventListener("click", () => navEditor(1));
  window.addEventListener("resize", () => { if (ed) buildEditor(); });

  // ------------------------------------------------------------ wiring
  $("#filter").addEventListener("change", (e) => {
    filter = e.target.value;
    try { localStorage.setItem("pp-filter", filter); } catch (_) {}
    renderGrid();
  });
  $("#batch").addEventListener("change", (e) => {
    batch = e.target.value;
    try { localStorage.setItem("pp-batch", batch); } catch (_) {}
    renderGrid();
  });
  $("#mask").addEventListener("change", (e) => {
    document.body.classList.toggle("mask-on", e.target.checked);
    try { localStorage.setItem("pp-mask", e.target.checked ? "1" : "0"); } catch (_) {}
  });
  $("#make-pair").addEventListener("click", () => {
    if (selection.length !== 2) return;
    const id = makePair(selection[0], selection[1]);
    if (id) openEditor("pair", id);
  });
  $("#sel-clear").addEventListener("click", () => { selection = []; renderGrid(); });
  $("#export").addEventListener("click", doExport);
  $("#upload").addEventListener("click", startUpload);

  // "The photos in <folder> are never changed; ..." with the folder's name (full path on hover)
  function renderWhere(p) {
    const code = (text, title) => { const c = document.createElement("code"); c.textContent = text; c.title = title; return c; };
    const name = p.folder.split("/").filter(Boolean).pop() || p.folder;
    const el = $("#lede-where");
    if (p.layout === "legacy") {
      el.replaceChildren("The photos in ", code("originals", p.folder + "/originals"), " are never changed; picks are saved in ",
        code("picks.json", p.picks), " and the export in ", code("board", p.board), ".");
    } else {
      el.replaceChildren("The photos in ", code(name, p.folder), " are never changed; picks and exports are kept in its ",
        code(".photo-picker", p.state), " folder.");
    }
  }
  async function load(initial) {
    const r = await fetch("/api/photos");
    const data = await r.json();
    photos = data.photos.filter((p) => !p.error);
    byName = new Map(photos.map((p) => [p.name, p]));
    if (initial || (!dirty && !saveTimer && !saving)) state = data.state;
    boardInfo = data.board || boardInfo;
    renderWhere(data.paths);
    document.title = `Photo picker, ${data.paths.folder.split("/").pop() || data.paths.folder}`;
    selection = selection.filter((n) => byName.has(n));
    renderBoardInfo();
    renderGrid();
    if (ed) { if ((ed.type === "photo" && !byName.has(ed.key)) || (ed.type === "pair" && !pairOf(ed.key))) closeEditor(); }
    const broken = data.photos.filter((p) => p.error);
    if (initial && broken.length) toast(`${broken.length} photos could not be read`, broken.map((b) => b.name).join(", "), "warn");
  }
  try { filter = localStorage.getItem("pp-filter") || "all"; } catch (_) {}
  const fr = document.querySelector(`#filter input[value="${filter}"]`);
  if (fr) fr.checked = true; else filter = "all";
  try { batch = localStorage.getItem("pp-batch") || "all"; } catch (_) {}
  let maskOn = true;
  try { maskOn = localStorage.getItem("pp-mask") !== "0"; } catch (_) {}
  $("#mask").checked = maskOn;
  document.body.classList.toggle("mask-on", maskOn);
  load(true).catch((e) => toast("Could not load the photos", e.message, "bad"));
  window.addEventListener("focus", () => { if (!ed) load(false).catch(() => {}); });
  window.PhotoPicker = { get state() { return state; }, openEditor, makePair, flush, startUpload };
})();
