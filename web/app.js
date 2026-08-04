'use strict';

// ---------------------------------------------------------------- state

let state = null;        // /api/state payload + derived indexes
let sel = null;          // selected node id
let linkMode = false;
let linkFrom = null;
let activeCol = null;    // collection id currently viewed
let colIds = null;       // materialized ids of activeCol
let lastQueryIds = null; // query result ids, null = show all
let vb = null;           // svg viewBox {x,y,w,h}
let layoutXY = {};       // node id -> {x,y,w,h} of last layout
let pmNodeId = null;     // node pending copy-to-system
let dlgState = null;     // {resolve, withInput} of the open dialog

const $ = s => document.querySelector(s);

const measureCtx = document.createElement('canvas').getContext('2d');
measureCtx.font = '12.5px "Segoe UI", "Microsoft YaHei", "PingFang SC", sans-serif';
const measure = t => measureCtx.measureText(t).width;

// ---------------------------------------------------------------- dialogs (prompt/confirm are disabled in embedded webviews)

function openDlg({ title, hint, input, value, placeholder, okText }) {
  return new Promise(resolve => {
    dlgState = { resolve, withInput: !!input };
    $('#dlgTitle').textContent = title;
    $('#dlgHint').textContent = hint || '';
    const inp = $('#dlgInput');
    inp.hidden = !input;
    inp.value = value || '';
    inp.placeholder = placeholder || '';
    $('#dlgOk').textContent = okText || '确定';
    $('#dlg').hidden = false;
    if (input) setTimeout(() => { inp.focus(); inp.select(); }, 0);
  });
}

function closeDlg(val) {
  if (!dlgState) return;
  $('#dlg').hidden = true;
  const st = dlgState;
  dlgState = null;
  st.resolve(val);
}

// resolves string | null
const askText = (title, opts = {}) => openDlg({ title, input: true, ...opts });
// resolves boolean
const askYes = (title, hint) => openDlg({ title, hint }).then(v => v === true);

// ---------------------------------------------------------------- api

async function call(op, params = {}) {
  let r;
  try {
    r = await fetch('/api/op', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ op, ...params }),
    });
  } catch (e) {
    showConn('server');
    throw e;
  }
  const j = await r.json();
  if (!j.ok) {
    toast(j.error || '操作失败', true);
    throw new Error(j.error || op);
  }
  return j;
}

async function refresh() {
  let r;
  try {
    r = await fetch('/api/state', { cache: 'no-store' });
    state = await r.json();
  } catch (e) {
    showConn('server');
    return;
  }
  hideConn();
  state.nodeById = {};
  state.nodes.forEach(n => (state.nodeById[n.id] = n));
  state.isTag = {};
  state.childrenOf = {};
  state.edges.forEach(e => {
    if (e.kind === 'is') {
      state.isTag[e.parent] = true;
      (state.childrenOf[e.parent] = state.childrenOf[e.parent] || []).push(e.child);
    }
  });
  if (sel && !state.nodeById[sel]) sel = null;
  if (linkFrom && !state.nodeById[linkFrom]) linkFrom = null;
  if (activeCol && !state.collections.some(c => c.id === activeCol)) {
    activeCol = null;
    colIds = null;
  }
  if (activeCol) {
    try {
      colIds = (await call('col.materialize', { id: activeCol })).ids;
    } catch (e) {
      activeCol = null;
      colIds = null;
    }
  } else if ($('#queryInput').value.trim()) {
    try {
      lastQueryIds = (await call('query', {
        expr: $('#queryInput').value.trim(),
        assertedOnly: $('#chkAsserted').checked,
      })).ids;
    } catch (e) {
      lastQueryIds = null;
      $('#queryInfo').textContent = '';
    }
  } else {
    lastQueryIds = null;
  }
  renderAll();
}

function resetView() {
  sel = null;
  linkFrom = null;
  activeCol = null;
  colIds = null;
  lastQueryIds = null;
  vb = null;
  $('#queryInput').value = '';
  $('#queryInfo').textContent = '';
}

// ---------------------------------------------------------------- connection overlay

function showConn(kind) {
  const box = $('#conn');
  if (kind === 'file') {
    $('#connTitle').textContent = '打开方式不对';
    $('#connMsg').textContent =
      '这个页面需要通过本地服务访问，直接打开 html 文件是不行的。先启动服务器，再用浏览器访问：';
    $('#connCmd').textContent = 'http://127.0.0.1:8787';
  } else {
    $('#connTitle').textContent = '连不上后端服务';
    $('#connMsg').textContent = '服务可能没在运行。启动它然后点重试：';
    $('#connCmd').textContent =
      'taglens_server.exe --port 8787\n（完整命令见项目 README.md）';
  }
  box.hidden = false;
}

function hideConn() {
  $('#conn').hidden = true;
}

// ---------------------------------------------------------------- helpers

function toast(msg, isErr, ms) {
  const t = $('#toast');
  t.textContent = msg;
  t.classList.toggle('err', !!isErr);
  t.hidden = false;
  clearTimeout(toast._t);
  toast._t = setTimeout(() => (t.hidden = true), ms || 4200);
}

function nsHue(label) {
  const i = label.indexOf(':');
  if (i <= 0) return null;
  const ns = label.slice(0, i);
  let h = 0;
  for (const ch of ns) h = (h * 31 + ch.codePointAt(0)) >>> 0;
  return h % 360;
}

function srcClass(source) {
  if (source === 'human') return 'b-human';
  if (source.startsWith('rule:')) return 'b-rule';
  return 'b-model';
}

function srcText(source) {
  if (source === 'human') return '人工';
  if (source.startsWith('rule:')) return '规则';
  return 'AI 推断';
}

function labelOf(id) {
  const n = state.nodeById[id];
  return n ? n.label : id;
}

function listIds() {
  if (activeCol && colIds) return colIds;
  if (lastQueryIds) return lastQueryIds;
  return state.nodes.map(n => n.id).sort((a, b) => labelOf(a).localeCompare(labelOf(b)));
}

function el(name, attrs) {
  const e = document.createElementNS('http://www.w3.org/2000/svg', name);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  return e;
}

function div(cls, text) {
  const d = document.createElement('div');
  if (cls) d.className = cls;
  if (text != null) d.textContent = text;
  return d;
}

function btn(cls, text, onClick, title) {
  const b = document.createElement('button');
  b.type = 'button';
  if (cls) b.className = cls;
  b.textContent = text;
  if (title) b.title = title;
  b.addEventListener('click', onClick);
  return b;
}

function badge(cls, text, title) {
  const s = document.createElement('span');
  s.className = 'badge ' + cls;
  s.textContent = text;
  if (title) s.title = title;
  return s;
}

// ---------------------------------------------------------------- render: all

function renderAll() {
  renderSystems();
  renderList();
  renderDetail();
  renderCollections();
  renderGraph();
  renderDatalist();
  $('#emptyHint').hidden = state.nodes.length > 0;
}

function renderDatalist() {
  const dl = $('#labelList');
  dl.innerHTML = '';
  const seen = new Set();
  state.nodes.forEach(n => {
    if (seen.has(n.label)) return;
    seen.add(n.label);
    const o = document.createElement('option');
    o.value = n.label;
    dl.appendChild(o);
  });
}

function renderSystems() {
  const s = $('#sysSelect');
  s.innerHTML = '';
  state.systems.forEach(sys => {
    if (sys.archived) return; // archived systems live in the manage dialog
    const o = document.createElement('option');
    o.value = sys.id;
    o.textContent = sys.name;
    if (sys.active) o.selected = true;
    s.appendChild(o);
  });
}

// ---------------------------------------------------------------- render: list

function renderList() {
  const box = $('#nodeList');
  box.innerHTML = '';
  const ids = listIds();
  const total = state.nodes.length;
  $('#nodeCount').textContent =
    ids.length === total ? `(${total})` : `(显示 ${ids.length} / 共 ${total})`;

  const banner = $('#colBanner');
  banner.innerHTML = '';
  if (activeCol) {
    const c = state.collections.find(x => x.id === activeCol);
    const chip = document.createElement('span');
    chip.className = 'chip';
    chip.textContent = `集合：${c ? c.name : '?'} ×`;
    chip.title = '退出集合视图';
    chip.addEventListener('click', () => {
      activeCol = null;
      colIds = null;
      refresh();
    });
    banner.appendChild(chip);
  }

  const col = activeCol ? state.collections.find(x => x.id === activeCol) : null;
  ids.forEach(id => {
    const n = state.nodeById[id];
    if (!n) return;
    const row = div('lrow' + (id === sel ? ' active' : ''));
    const lbl = div('lbl', n.label);
    lbl.title = n.label + (n.ref ? '\n' + n.ref : '');
    row.appendChild(lbl);
    if (n.ref) row.appendChild(badge('b-ref', '文件', n.ref));
    if (state.isTag[id]) {
      const cnt = (state.childrenOf[id] || []).length;
      row.appendChild(badge('b-is', '标签·' + cnt, `有 ${cnt} 个节点把它当标签`));
    }
    if (col && col.patch && col.patch[id] === 1)
      row.appendChild(badge('b-patch', '手工加入', '被手工加进这个集合（优先于筛选条件）'));
    row.addEventListener('click', () => select(id));
    box.appendChild(row);
  });
}

// ---------------------------------------------------------------- render: detail

function select(id) {
  sel = id;
  renderList();
  renderDetail();
  renderGraph();
}

function renderDetail() {
  const card = $('#detailCard');
  const box = $('#detail');
  if (!sel || !state.nodeById[sel]) {
    card.hidden = true;
    return;
  }
  card.hidden = false;
  box.innerHTML = '';
  const n = state.nodeById[sel];

  const name = document.createElement('input');
  name.className = 'name-input';
  name.value = n.label;
  name.title = '改名后按 Enter 保存';
  name.addEventListener('keydown', async ev => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      const v = name.value.trim();
      if (v && v !== n.label) {
        await call('node.rename', { id: sel, label: v });
        await refresh();
      }
    }
  });
  box.appendChild(name);
  if (n.ref) box.appendChild(div('ref-line', '文件：' + n.ref));

  // outgoing edges: this node's own tags / aliases
  box.appendChild(Object.assign(document.createElement('h4'), { textContent: '它身上的标签' }));
  const outs = state.edges.filter(e => e.child === sel);
  if (!outs.length) box.appendChild(div('hint', '还没有标签，用下面的输入框打一个'));
  outs.forEach(e => {
    const row = div('drow');
    row.appendChild(badge(e.kind === 'is' ? 'b-is' : 'b-as',
      e.kind === 'is' ? 'is' : 'as·别名'));
    const lbl = div('lbl', labelOf(e.parent));
    lbl.title = '点击选中这个标签';
    lbl.addEventListener('click', () => select(e.parent));
    row.appendChild(lbl);
    row.appendChild(badge(srcClass(e.source), srcText(e.source),
      `来源 ${e.source} · 置信度 ${e.confidence}`));
    row.appendChild(btn('x', '×', async () => {
      await call('edge.del', { child: e.child, parent: e.parent, kind: e.kind });
      await refresh();
    }, '摘掉这个标签'));
    box.appendChild(row);
  });

  // add tag
  const form = document.createElement('form');
  form.className = 'row';
  const inp = document.createElement('input');
  inp.placeholder = '打标签（不存在会自动创建）';
  inp.setAttribute('list', 'labelList');
  inp.style.flex = '1';
  inp.style.marginBottom = '0';
  const kindSel = document.createElement('select');
  kindSel.innerHTML = '<option value="is">is·标签</option><option value="as">as·别名</option>';
  const srcSel = document.createElement('select');
  srcSel.title = '这条关系是谁标的';
  srcSel.innerHTML =
    '<option value="human">人工</option><option value="rule:auto">规则</option><option value="model:demo@1">AI 推断</option>';
  const go = btn('mini', '打上', () => form.requestSubmit());
  form.append(inp, kindSel, srcSel, go);
  form.addEventListener('submit', async ev => {
    ev.preventDefault();
    const label = inp.value.trim();
    if (!label) return;
    await call('tag.apply', {
      item: sel,
      label,
      kind: kindSel.value,
      source: srcSel.value,
      confidence: srcSel.value.startsWith('model') ? 0.6 : 1,
    });
    inp.value = '';
    await refresh();
  });
  box.appendChild(form);

  // effective tags (closure computed by the library)
  box.appendChild(Object.assign(document.createElement('h4'), {
    textContent: '生效标签（含上级传递）',
  }));
  const effBox = div('');
  if (!n.effective.length) effBox.appendChild(div('hint', '（无）'));
  n.effective.forEach(t => {
    const c = document.createElement('span');
    c.className = 'chip';
    c.textContent = labelOf(t);
    c.title = '直接标签 + 沿 is 边逐级传上去的标签；点击可选中';
    c.addEventListener('click', () => select(t));
    effBox.appendChild(c);
  });
  box.appendChild(effBox);

  // incoming is-edges: who carries this node as a tag
  const kids = state.childrenOf[sel] || [];
  if (kids.length) {
    box.appendChild(Object.assign(document.createElement('h4'), {
      textContent: `谁挂着这个标签（${kids.length}）`,
    }));
    kids.slice(0, 12).forEach(k => {
      const c = document.createElement('span');
      c.className = 'chip';
      c.textContent = labelOf(k);
      c.addEventListener('click', () => select(k));
      box.appendChild(c);
    });
    if (kids.length > 12) box.appendChild(div('hint', `…还有 ${kids.length - 12} 个`));
  }

  // collection patch controls
  if (activeCol) {
    const c = state.collections.find(x => x.id === activeCol);
    const cur = c && c.patch ? c.patch[sel] : undefined;
    box.appendChild(Object.assign(document.createElement('h4'), {
      textContent: `在集合「${c ? c.name : ''}」中`,
    }));
    const row = div('row');
    row.appendChild(btn('mini' + (cur === 1 ? ' on' : ''), '强制加入', async () => {
      await call('col.patch', { id: activeCol, node: sel, action: 1 });
      await refresh();
    }, '不管筛选条件命不命中，都放进这个集合'));
    row.appendChild(btn('mini' + (cur === -1 ? ' on' : ''), '强制排除', async () => {
      await call('col.patch', { id: activeCol, node: sel, action: -1 });
      await refresh();
    }, '不管筛选条件命不命中，都从这个集合剔除'));
    row.appendChild(btn('mini', '取消手工修正', async () => {
      await call('col.patch', { id: activeCol, node: sel, action: 0 });
      await refresh();
    }));
    box.appendChild(row);
  }

  // actions
  const acts = div('row');
  acts.appendChild(btn('mini', '复制到其他系统…', () => openPromote(sel)));
  acts.appendChild(btn('mini danger', '删除节点', async () => {
    const yes = await askYes(`删除节点「${n.label}」？`, '它身上的所有关系会一起删除。');
    if (!yes) return;
    await call('node.delete', { id: sel });
    sel = null;
    await refresh();
  }));
  box.appendChild(acts);
}

// ---------------------------------------------------------------- render: collections

function renderCollections() {
  const box = $('#colList');
  box.innerHTML = '';
  if (!state.collections.length) {
    box.appendChild(div('hint', '还没有集合。在「筛选」里输入条件后点「存为集合」。'));
    return;
  }
  state.collections.forEach(c => {
    const row = div('lrow' + (c.id === activeCol ? ' active' : ''));
    const lbl = div('lbl', c.name);
    lbl.title = c.query ? `筛选条件：${c.query}` : '（无筛选条件，纯手工集合）';
    row.appendChild(lbl);
    const patches = c.patch ? Object.keys(c.patch).length : 0;
    if (patches) row.appendChild(badge('b-patch', `手工修正 ${patches}`));
    row.appendChild(btn('mini danger', '删', async ev => {
      ev.stopPropagation();
      const yes = await askYes(`删除集合「${c.name}」？`, '只删除这个保存的筛选，不影响节点本身。');
      if (!yes) return;
      await call('col.delete', { id: c.id });
      if (activeCol === c.id) {
        activeCol = null;
        colIds = null;
      }
      await refresh();
    }, '删除这个集合'));
    row.addEventListener('click', async () => {
      if (activeCol === c.id) {
        activeCol = null;
        colIds = null;
        renderAll();
      } else {
        activeCol = c.id;
        lastQueryIds = null;
        colIds = (await call('col.materialize', { id: c.id })).ids;
        renderAll();
      }
    });
    box.appendChild(row);
  });
}

// ---------------------------------------------------------------- render: graph

function displayLabel(n) {
  let t = n.label;
  const max = 224;
  if (measure(t) <= max) return t;
  while (t.length > 1 && measure(t + '…') > max) t = t.slice(0, -1);
  return t + '…';
}

function renderGraph() {
  const svg = $('#dag');
  svg.innerHTML = '';
  const showItems = $('#chkShowItems').checked;
  const nodes = state.nodes.filter(n => showItems || state.isTag[n.id] || n.id === sel);
  if (!nodes.length) return;
  const idset = new Set(nodes.map(n => n.id));
  const edges = state.edges.filter(e => idset.has(e.child) && idset.has(e.parent));

  // layering: parents (more general) above, children below
  const parents = {};
  const childs = {};
  edges.forEach(e => {
    (parents[e.child] = parents[e.child] || []).push(e.parent);
    (childs[e.parent] = childs[e.parent] || []).push(e.child);
  });
  const layer = {};
  const visiting = {};
  const L = id => {
    if (layer[id] != null) return layer[id];
    if (visiting[id]) return 0;
    visiting[id] = 1;
    const ps = parents[id] || [];
    const v = ps.length ? 1 + Math.max(...ps.map(L)) : 0;
    visiting[id] = 0;
    layer[id] = v;
    return v;
  };
  nodes.forEach(n => L(n.id));
  const connected = new Set();
  edges.forEach(e => {
    connected.add(e.child);
    connected.add(e.parent);
  });
  let maxL = 0;
  nodes.forEach(n => {
    if (connected.has(n.id)) maxL = Math.max(maxL, layer[n.id]);
  });
  nodes.forEach(n => {
    if (!connected.has(n.id)) layer[n.id] = maxL + (connected.size ? 1 : 0);
  });

  const byLayer = [];
  nodes.forEach(n => {
    const l = layer[n.id];
    (byLayer[l] = byLayer[l] || []).push(n);
  });

  // barycenter ordering, a few alternating sweeps
  const pos = {};
  byLayer.forEach(arr => arr.forEach((n, i) => (pos[n.id] = i)));
  for (let pass = 0; pass < 4; pass++) {
    const useParents = pass % 2 === 0;
    byLayer.forEach(arr => {
      arr.forEach(n => {
        const nb = (useParents ? parents[n.id] : childs[n.id]) || [];
        const vals = nb.filter(x => pos[x] != null).map(x => pos[x]);
        n._bc = vals.length ? vals.reduce((a, b) => a + b, 0) / vals.length : pos[n.id];
      });
      arr.sort((a, b) => a._bc - b._bc);
      arr.forEach((n, i) => (pos[n.id] = i));
    });
  }

  // coordinates
  const PADX = 16, GAP = 26, ROWH = 108, H = 32;
  const widthOf = n => Math.min(260, Math.max(64, measure(displayLabel(n)) + PADX * 2));
  const layerW = Array.from(byLayer, arr =>
    arr ? arr.reduce((s, n) => s + widthOf(n), 0) + GAP * (arr.length - 1) : 0);
  const maxW = Math.max(1, ...layerW);
  layoutXY = {};
  byLayer.forEach((arr, li) => {
    if (!arr) return;
    let x = (maxW - layerW[li]) / 2;
    arr.forEach(n => {
      const w = widthOf(n);
      layoutXY[n.id] = { x, y: 40 + li * ROWH, w, h: H };
      x += w + GAP;
    });
  });

  // defs: arrowheads
  const defs = el('defs', {});
  [['arr-is', '#5b7cff'], ['arr-as', '#b98bff']].forEach(([id, color]) => {
    const m = el('marker', {
      id, viewBox: '0 0 10 10', refX: 9, refY: 5,
      markerWidth: 7, markerHeight: 7, orient: 'auto-start-reverse',
    });
    m.appendChild(el('path', { d: 'M 0 0 L 10 5 L 0 10 z', fill: color }));
    defs.appendChild(m);
  });
  svg.appendChild(defs);

  const gEdges = el('g', {});
  const gNodes = el('g', {});
  svg.appendChild(gEdges);
  svg.appendChild(gNodes);

  edges.forEach(e => {
    const c = layoutXY[e.child], p = layoutXY[e.parent];
    if (!c || !p) return;
    const x1 = c.x + c.w / 2, y1 = c.y;
    const x2 = p.x + p.w / 2, y2 = p.y + p.h;
    const path = el('path', {
      d: `M ${x1} ${y1} C ${x1} ${y1 - 46}, ${x2} ${y2 + 46}, ${x2} ${y2}`,
      class: 'edge ' + e.kind,
      'marker-end': `url(#arr-${e.kind})`,
    });
    path.dataset.child = e.child;
    const t = el('title', {});
    t.textContent = `${labelOf(e.child)} —${e.kind}→ ${labelOf(e.parent)}\n来源 ${e.source} · 置信度 ${e.confidence}`;
    path.appendChild(t);
    gEdges.appendChild(path);
  });

  nodes.forEach(n => {
    const q = layoutXY[n.id];
    const cls = 'node' + (state.isTag[n.id] ? ' tag' : ' item') +
      (n.id === sel ? ' sel' : '') + (n.id === linkFrom ? ' linkfrom' : '');
    const g = el('g', { class: cls, transform: `translate(${q.x},${q.y})` });
    g.dataset.id = n.id;
    const hue = nsHue(n.label);
    const rect = el('rect', { width: q.w, height: q.h, rx: 8 });
    if (hue != null) rect.style.stroke = `hsl(${hue} 55% 55%)`;
    g.appendChild(rect);
    const txt = el('text', { x: q.w / 2, y: q.h / 2 + 4.5, 'text-anchor': 'middle' });
    txt.textContent = (n.ref ? '▤ ' : '') + displayLabel(n);
    g.appendChild(txt);
    const tt = el('title', {});
    tt.textContent = n.label + (n.ref ? '\n文件: ' + n.ref : '') +
      (n.effective.length ? '\n生效标签: ' + n.effective.map(labelOf).join(', ') : '');
    g.appendChild(tt);
    g.addEventListener('click', ev => {
      ev.stopPropagation();
      onNodeClick(n.id);
    });
    g.addEventListener('mouseenter', () => highlight(n.id, true));
    g.addEventListener('mouseleave', () => highlight(n.id, false));
    gNodes.appendChild(g);
  });

  if (!vb) fit();
  applyVb();
}

function highlight(id, on) {
  const n = state.nodeById[id];
  if (!n) return;
  const hot = new Set([id, ...n.effective]);
  document.querySelectorAll('#dag .node').forEach(g => {
    g.classList.toggle('hl', on && hot.has(g.dataset.id) && g.dataset.id !== id);
  });
  document.querySelectorAll('#dag path.edge').forEach(p => {
    p.classList.toggle('hl', on && p.dataset.child === id);
  });
}

function onNodeClick(id) {
  if (linkMode) {
    if (!linkFrom) {
      linkFrom = id;
      renderGraph();
      toast(`已选「${labelOf(id)}」，再点一个节点作为它的标签`);
      return;
    }
    if (linkFrom === id) {
      linkFrom = null;
      renderGraph();
      return;
    }
    const kind = $('#linkKind').value;
    const source = $('#linkSource').value;
    call('edge.add', {
      child: linkFrom,
      parent: id,
      kind,
      source,
      confidence: source.startsWith('model') ? 0.6 : 1,
    })
      .then(() => {
        toast(`已连线：${labelOf(linkFrom)} —${kind}→ ${labelOf(id)}`);
        linkFrom = null;
        return refresh();
      })
      .catch(() => {
        linkFrom = null;
        renderGraph();
      });
    return;
  }
  select(id);
}

// pan / zoom
function fit() {
  const ids = Object.keys(layoutXY);
  if (!ids.length) return;
  let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  ids.forEach(id => {
    const q = layoutXY[id];
    x0 = Math.min(x0, q.x);
    y0 = Math.min(y0, q.y);
    x1 = Math.max(x1, q.x + q.w);
    y1 = Math.max(y1, q.y + q.h);
  });
  const pad = 60;
  vb = { x: x0 - pad, y: y0 - pad, w: x1 - x0 + pad * 2, h: y1 - y0 + pad * 2 };
  const svg = $('#dag');
  const ar = svg.clientWidth / Math.max(1, svg.clientHeight);
  if (vb.w / vb.h < ar) {
    const w = vb.h * ar;
    vb.x -= (w - vb.w) / 2;
    vb.w = w;
  } else {
    const h = vb.w / ar;
    vb.y -= (h - vb.h) / 2;
    vb.h = h;
  }
  applyVb();
}

function applyVb() {
  if (vb) $('#dag').setAttribute('viewBox', `${vb.x} ${vb.y} ${vb.w} ${vb.h}`);
}

function wireGraphNav() {
  const svg = $('#dag');
  svg.addEventListener('wheel', ev => {
    if (!vb) return;
    ev.preventDefault();
    const k = ev.deltaY > 0 ? 1.15 : 1 / 1.15;
    const r = svg.getBoundingClientRect();
    const mx = vb.x + ((ev.clientX - r.left) / r.width) * vb.w;
    const my = vb.y + ((ev.clientY - r.top) / r.height) * vb.h;
    vb = { x: mx - (mx - vb.x) * k, y: my - (my - vb.y) * k, w: vb.w * k, h: vb.h * k };
    applyVb();
  }, { passive: false });
  let drag = null;
  svg.addEventListener('mousedown', ev => {
    if (ev.target.closest('.node')) return;
    drag = { x: ev.clientX, y: ev.clientY, vx: vb ? vb.x : 0, vy: vb ? vb.y : 0 };
  });
  window.addEventListener('mousemove', ev => {
    if (!drag || !vb) return;
    const r = svg.getBoundingClientRect();
    vb.x = drag.vx - ((ev.clientX - drag.x) / r.width) * vb.w;
    vb.y = drag.vy - ((ev.clientY - drag.y) / r.height) * vb.h;
    applyVb();
  });
  window.addEventListener('mouseup', () => (drag = null));
}

// ---------------------------------------------------------------- copy to system (promote)

async function openPromote(nodeId) {
  pmNodeId = nodeId;
  let others = state.systems.filter(s => !s.active && !s.archived);
  if (!others.length) {
    const nm = await askText('还没有其他系统，先建一个目标系统', {
      placeholder: '新系统名称',
      hint: '建好后会弹出复制窗口；不会切换当前系统。',
    });
    if (nm == null || !nm.trim()) return;
    await call('system.create', { name: nm.trim(), activate: false });
    await refresh();
    others = state.systems.filter(s => !s.active && !s.archived);
    if (!others.length) return;
  }
  const t = $('#pmTarget');
  t.innerHTML = '';
  others.forEach(s => {
    const o = document.createElement('option');
    o.value = s.id;
    o.textContent = s.name;
    t.appendChild(o);
  });
  $('#pmWhat').textContent = `把「${labelOf(nodeId)}」从当前系统复制到：`;
  $('#pm').hidden = false;
}

// ---------------------------------------------------------------- manage systems

function renderMgr() {
  const box = $('#mgrList');
  box.innerHTML = '';
  state.systems.forEach(s => {
    const row = div('mrow');
    const name = div('mname', s.name);
    if (s.active) name.appendChild(badge('b-human', '当前'));
    if (s.archived) name.appendChild(badge('', '已归档'));
    row.appendChild(name);
    const acts = div('macts');
    if (!s.active && !s.archived)
      acts.appendChild(btn('mini', '切换', async () => {
        await call('system.activate', { id: s.id });
        resetView();
        await refresh();
        renderMgr();
      }, '把它设为当前系统'));
    acts.appendChild(btn('mini', 'fork', async () => {
      const nm = await askText('fork：复制出一套新系统', {
        value: s.name + ' (fork)',
        hint: '节点、关系、集合全部复制一份，之后两边互不影响。',
      });
      if (nm == null || !nm.trim()) return;
      await call('system.fork', { id: s.id, name: nm.trim() });
      toast('已 fork');
      await refresh();
      renderMgr();
    }));
    if (s.archived)
      acts.appendChild(btn('mini', '恢复', async () => {
        await call('system.archive', { id: s.id, archived: false });
        await refresh();
        renderMgr();
      }));
    else
      acts.appendChild(btn('mini', '归档', async () => {
        await call('system.archive', { id: s.id, archived: true });
        if (s.active) resetView();
        await refresh();
        renderMgr();
      }, '收起来但保留数据，随时可恢复'));
    acts.appendChild(btn('mini danger', '删除', async () => {
      const yes = await askYes(`删除整套「${s.name}」？`,
        '其中的节点、关系、集合会一起删除，不可恢复。');
      if (!yes) return;
      await call('system.delete', { id: s.id });
      resetView();
      await refresh();
      renderMgr();
    }));
    row.appendChild(acts);
    box.appendChild(row);
  });
}

// ---------------------------------------------------------------- demo seed (goes into its own system)

async function seedDemo() {
  const b = $('#btnSeed');
  b.disabled = true;
  try {
    const r = await call('system.create', { name: '演示：短片项目' });
    await call('system.activate', { id: r.id });
    const id = {};
    const N = async (label, ref) =>
      (id[label] = (await call('node.add', { label, ref: ref || '' })).id);
    const E = (c, p, kind, source, confidence) =>
      call('edge.add', {
        child: id[c], parent: id[p], kind: kind || 'is',
        source: source || 'human', confidence: confidence == null ? 1 : confidence,
      });
    for (const t of ['项目:demo短片', '重点资产', '角色:主角', '角色:反派', '场景:废墟',
                     '类型:模型', '类型:贴图', '类型:场景文件', '类型:文档',
                     '部门:建模', '部门:灯光', '状态:已评审', '状态:定稿', '主角'])
      await N(t);
    await E('角色:主角', '项目:demo短片');
    await E('角色:主角', '重点资产');       // 一个标签两个上级：这就是 DAG
    await E('角色:反派', '项目:demo短片');
    await E('场景:废墟', '项目:demo短片');
    await E('状态:定稿', '状态:已评审');     // 标签给标签打标签
    await E('主角', '角色:主角', 'as');      // 别名：搜「主角」也能命中
    await N('主角_高模.fbx', 'E:/assets/hero_hi.fbx');
    await N('主角_贴图_4k.png', 'E:/assets/hero_tex.png');
    await N('废墟_主场景.blend', 'E:/scenes/ruins.blend');
    await N('分镜说明.docx', 'E:/docs/storyboard.docx');
    await N('灯光测试_v3.png', 'E:/render/light_v3.png');
    await E('主角_高模.fbx', '角色:主角');
    await E('主角_高模.fbx', '类型:模型', 'is', 'rule:auto');
    await E('主角_高模.fbx', '部门:建模');
    await E('主角_贴图_4k.png', '角色:主角');
    await E('主角_贴图_4k.png', '类型:贴图', 'is', 'rule:auto');
    await E('主角_贴图_4k.png', '状态:定稿');
    await E('废墟_主场景.blend', '场景:废墟');
    await E('废墟_主场景.blend', '类型:场景文件', 'is', 'rule:auto');
    await E('废墟_主场景.blend', '部门:灯光');
    await E('分镜说明.docx', '项目:demo短片');
    await E('分镜说明.docx', '类型:文档', 'is', 'rule:auto');
    await E('分镜说明.docx', '状态:已评审');
    await E('灯光测试_v3.png', '类型:贴图', 'is', 'rule:auto');
    await E('灯光测试_v3.png', '场景:废墟', 'is', 'model:demo@1', 0.62);
    resetView();
    await refresh();
    toast('演示数据在独立系统「演示：短片项目」里，不想要了就在「管理…」里整套删除。' +
      '试试：查 角色:*；或勾「隐藏 AI 推断」再查 场景:废墟，AI 标的那张图会被滤掉。', false, 9000);
  } finally {
    b.disabled = false;
  }
}

// ---------------------------------------------------------------- wiring

async function runQuery() {
  const expr = $('#queryInput').value.trim();
  activeCol = null;
  colIds = null;
  if (!expr) {
    lastQueryIds = null;
    $('#queryInfo').textContent = '';
    renderAll();
    return;
  }
  try {
    const r = await call('query', { expr, assertedOnly: $('#chkAsserted').checked });
    lastQueryIds = r.ids;
    $('#queryInfo').textContent = `命中 ${r.ids.length} 个节点`;
    renderAll();
  } catch (e) {
    $('#queryInfo').textContent = '筛选出错（语法见「这是什么？」）';
  }
}

function wire() {
  $('#addForm').addEventListener('submit', async ev => {
    ev.preventDefault();
    const label = $('#addLabel').value.trim();
    if (!label) return;
    const r = await call('node.add', { label, ref: $('#addRef').value.trim() });
    $('#addLabel').value = '';
    $('#addRef').value = '';
    await refresh();
    select(r.id);
  });

  $('#queryForm').addEventListener('submit', ev => {
    ev.preventDefault();
    runQuery();
  });
  $('#chkAsserted').addEventListener('change', () => {
    if ($('#queryInput').value.trim()) runQuery();
  });
  $('#btnSaveCol').addEventListener('click', async () => {
    const q = $('#queryInput').value.trim();
    if (!q) {
      toast('先在上面输入筛选条件', true);
      return;
    }
    const name = await askText('给这个集合起个名字', { value: q });
    if (name == null || !name.trim()) return;
    await call('col.create', { name: name.trim(), query: q });
    await refresh();
  });

  $('#sysSelect').addEventListener('change', async ev => {
    try {
      await call('system.activate', { id: ev.target.value });
      resetView();
      await refresh();
    } catch (e) {
      renderSystems();
    }
  });

  $('#btnNewSys').addEventListener('click', async () => {
    const name = await askText('新建一套标签系统', {
      placeholder: '名称，如：三月交付整理',
      hint: '每套系统是独立的标签空间；建完自动切换过去。',
    });
    if (name == null || !name.trim()) return;
    await call('system.create', { name: name.trim() });
    resetView();
    await refresh();
  });

  $('#btnManageSys').addEventListener('click', () => {
    renderMgr();
    $('#mgr').hidden = false;
  });
  $('#mgrClose').addEventListener('click', () => ($('#mgr').hidden = true));
  $('#mgr').addEventListener('click', ev => {
    if (ev.target.id === 'mgr') $('#mgr').hidden = true;
  });

  $('#btnHelp').addEventListener('click', () => ($('#help').hidden = false));
  $('#helpClose').addEventListener('click', () => ($('#help').hidden = true));
  $('#help').addEventListener('click', ev => {
    if (ev.target.id === 'help') $('#help').hidden = true;
  });

  $('#chkShowItems').addEventListener('change', () => {
    vb = null;
    renderGraph();
  });
  $('#btnLinkMode').addEventListener('click', ev => {
    linkMode = !linkMode;
    linkFrom = null;
    ev.target.textContent = linkMode ? '退出连线模式' : '连线模式';
    ev.target.classList.toggle('on', linkMode);
    $('#linkBanner').hidden = !linkMode;
    renderGraph();
  });
  $('#btnFit').addEventListener('click', fit);
  $('#btnSeed').addEventListener('click', seedDemo);

  // dialogs
  $('#dlgOk').addEventListener('click', () =>
    closeDlg(dlgState && dlgState.withInput ? $('#dlgInput').value : true));
  $('#dlgCancel').addEventListener('click', () =>
    closeDlg(dlgState && dlgState.withInput ? null : false));
  $('#dlgInput').addEventListener('keydown', ev => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      closeDlg($('#dlgInput').value);
    }
  });
  $('#dlg').addEventListener('click', ev => {
    if (ev.target.id === 'dlg') closeDlg(dlgState && dlgState.withInput ? null : false);
  });

  $('#pmCancel').addEventListener('click', () => ($('#pm').hidden = true));
  $('#pmOk').addEventListener('click', async () => {
    if (!pmNodeId) return;
    try {
      const r = await call('promote', {
        nodeIds: [pmNodeId],
        dst: $('#pmTarget').value,
        includeClosure: $('#pmClosure').checked,
        includeInferred: $('#pmInferred').checked,
      });
      toast(`已复制 ${r.copied} 个节点（含它的标签）`);
      $('#pm').hidden = true;
    } catch (e) {
      // toast shown by call()
    }
  });
  $('#pm').addEventListener('click', ev => {
    if (ev.target.id === 'pm') $('#pm').hidden = true;
  });

  $('#btnRetry').addEventListener('click', () => refresh());

  window.addEventListener('keydown', ev => {
    if (ev.key !== 'Escape') return;
    if (!$('#dlg').hidden) closeDlg(dlgState && dlgState.withInput ? null : false);
    else if (!$('#pm').hidden) $('#pm').hidden = true;
    else if (!$('#mgr').hidden) $('#mgr').hidden = true;
    else if (!$('#help').hidden) $('#help').hidden = true;
  });

  wireGraphNav();
  window.addEventListener('resize', () => {
    if (vb) applyVb();
  });
}

// ---------------------------------------------------------------- boot

(function boot() {
  const warn = $('#bootWarn');
  if (warn) warn.hidden = true; // js is running, so assets loaded fine
  wire();
  if (location.protocol !== 'http:' && location.protocol !== 'https:') {
    showConn('file');
    return;
  }
  refresh();
})();
