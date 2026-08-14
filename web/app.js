'use strict';

// ================================================================ theme (before first render)

(function initTheme() {
  const saved = localStorage.getItem('tl.theme') || 'dark';
  document.documentElement.dataset.theme = saved;
})();

// ================================================================ state

let state = null;

const ui = {
  // 侧栏页签：'fs' 文件夹（工作区）| 'tree' 标签 | 'dag' 链路图
  // （'flat' 平铺在 v2.17 被文件夹视图取代，老值自动迁移）
  view: (v => (v === 'flat' ? 'fs' : v))(localStorage.getItem('tl.view')) || 'fs',
  // 工作区根目录（绝对路径，归一成反斜杠——fsNorm 在下面，这里只能内联一次）
  ws: (localStorage.getItem('tl.ws') || '').replace(/[/\\]+/g, '\\').replace(/\\+$/, ''),
  fsOpen: new Set(JSON.parse(localStorage.getItem('tl.fsopen') || '[]')),  // 展开的目录
  focus: null,          // selected item id -> main area
  gfocus: null,         // 图里被双击聚焦的节点（视觉聚焦：它和邻居居中，其余淡出到四周）
  ftext: '',
  ftags: [],
  fids: null,
  expanded: new Set(),
  expandedInit: false,
  vb: null,
  gpos: {},        // 力导向图的节点位置缓存（按透镜，增量刷新不跳位）
  gposSys: null,   // gpos 属于哪块透镜
  gfold: null,     // 折起来的标签 id 集合（按透镜存 localStorage）
  gfoldSys: null,  // gfold 属于哪块透镜
  mode: 'idle',    // 无选中时主区域放什么：'idle' 空态 | 'lark' 小飞书
  docMode: localStorage.getItem('tl.docmode') || 'read',  // 飞书文档：'read' 读正文 | 'web' 开网页
};

let dlgState = null;
let editState = null;
let pendingImg = null;
const probeCache = {};  // item id -> url.probe result

const $ = s => document.querySelector(s);

// ================================================================ helpers

function div(cls, text) {
  const d = document.createElement('div');
  if (cls) d.className = cls;
  if (text != null) d.textContent = text;
  return d;
}

function span(cls, text) {
  const s = document.createElement('span');
  if (cls) s.className = cls;
  if (text != null) s.textContent = text;
  return s;
}

function btn(cls, text, onClick, title) {
  const b = document.createElement('button');
  b.type = 'button';
  if (cls) b.className = cls;
  b.textContent = text;
  if (title) b.title = title;
  if (onClick) b.addEventListener('click', onClick);
  return b;
}

function svgEl(name, attrs) {
  const e = document.createElementNS('http://www.w3.org/2000/svg', name);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  return e;
}

const RM = matchMedia('(prefers-reduced-motion: reduce)').matches;

// CCD 式行左端空心圈
function ring(extra) {
  return span('pring' + (extra ? ' ' + extra : ''));
}

// 展开箭头（CCD 式：放在文字右边）
function chev() {
  return span('chev', '›');
}

// 悬停跑马灯结构：外层裁剪出省略号，内层是待滚动的整行文字
function mq(cls, text) {
  const w = span((cls ? cls + ' ' : '') + 'mq');
  w.appendChild(span('mq-in', text));
  return w;
}

// FLIP：重建列表前后量直接子元素（data-fid）的位置，旧行位移过去、新行淡入
function flipList(box, build) {
  const before = new Map();
  if (!RM)
    for (const el of box.children)
      if (el.dataset.fid) before.set(el.dataset.fid, el.getBoundingClientRect());
  build();
  if (RM || !before.size) return;
  let budget = 160;   // 行太多时只播前一批，别为动画卡住
  for (const el of box.children) {
    const id = el.dataset.fid;
    if (!id) continue;
    if (--budget < 0) break;
    const a = el.getBoundingClientRect();
    const b = before.get(id);
    if (!b) {
      el.animate([{ opacity: 0, transform: 'translateY(-4px)' }, { opacity: 1, transform: 'none' }],
        { duration: 170, easing: 'ease-out' });
      continue;
    }
    const dx = b.left - a.left, dy = b.top - a.top;
    if (Math.abs(dx) > .5 || Math.abs(dy) > .5)
      el.animate([{ transform: `translate(${dx}px,${dy}px)` }, { transform: 'none' }],
        { duration: 190, easing: 'cubic-bezier(.2,.7,.2,1)' });
  }
}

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

function hueOf(label) {
  const h = nsHue(label);
  if (h != null) return h;
  let v = 0;
  for (const ch of label) v = (v * 31 + ch.codePointAt(0)) >>> 0;
  return v % 360;
}

const KINDS = {
  file: { t: '文件', cls: 'kd-file', badge: 'k-file' },
  url: { t: '链接', cls: 'kd-url', badge: 'k-url' },
  text: { t: '文字', cls: 'kd-text', badge: 'k-text' },
  image: { t: '图片', cls: 'kd-image', badge: 'k-image' },
  tag: { t: '标签', cls: 'kd-tag', badge: 'k-tag' },
  'lark-task': { t: '飞书任务', cls: 'kd-lark', badge: 'k-lark' },
  'lark-approval': { t: '飞书审批', cls: 'kd-lark', badge: 'k-lark' },
  'lark-event': { t: '飞书日程', cls: 'kd-lark', badge: 'k-lark' },
  'lark-chat': { t: '飞书会话', cls: 'kd-lark', badge: 'k-lark' },
  'lark-msg': { t: '飞书消息', cls: 'kd-lark', badge: 'k-lark' },
};
const kindOf = k => KINDS[k] || { t: '条目', cls: 'kd-text', badge: 'k-text' };

function kindBadge(kind) {
  const k = kindOf(kind);
  return span('kbadge ' + k.badge, k.t);
}

function baseName(p) {
  const m = p.replace(/[\\/]+$/, '').match(/([^\\/]+)$/);
  return m ? m[1] : p;
}

function urlBrief(u) {
  try {
    const x = new URL(u);
    const tail = (x.pathname + x.search).replace(/\/$/, '');
    return x.host + (tail.length > 42 ? tail.slice(0, 42) + '…' : tail);
  } catch (e) {
    return u.length > 60 ? u.slice(0, 60) + '…' : u;
  }
}

function labelOf(id) {
  const n = state.itemById[id];
  return n ? n.label : id;
}

function todayStr() {
  const d = new Date();
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
}

function fmtDay(sec) {
  if (!sec) return '';
  const d = new Date(sec * 1000);
  return `${d.getMonth() + 1}-${String(d.getDate()).padStart(2, '0')}`;
}

function tagChip(label, opts = {}) {
  const c = span('tchip' + (opts.on ? ' on' : ''));
  const hue = nsHue(label);
  if (hue != null) c.style.setProperty('--h', hue);
  else c.classList.add('plain');
  c.appendChild(span('', label));
  if (opts.onRemove) {
    const x = span('x', '×');
    x.title = opts.removeTitle || '移除';
    x.addEventListener('click', ev => {
      ev.stopPropagation();
      opts.onRemove();
    });
    c.appendChild(x);
  }
  if (opts.onClick) c.addEventListener('click', ev => {
    ev.stopPropagation();
    opts.onClick();
  });
  if (opts.title) c.title = opts.title;
  return c;
}

// ================================================================ dialogs & menu

function openDlg({ title, hint, input, value, placeholder, okText }) {
  if (dlgState) closeDlg(dlgState.withInput ? null : false);
  return new Promise(resolve => {
    dlgState = { resolve, withInput: !!input };
    $('#dlgTitle').textContent = title || '';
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
  $('#dlg').hidden = true;
  const st = dlgState;
  dlgState = null;
  if (st) st.resolve(val);
}

const askText = (title, opts = {}) => openDlg({ title, input: true, ...opts });
const askYes = (title, hint) => openDlg({ title, hint }).then(v => v === true);

// 原生预览是系统窗口，永远盖在 DOM 上面——菜单/对话框弹出时把预览「掀帘」
// 隐掉（put_IsVisible FALSE，不导航不丢页面状态），全关了再放下来。
let veiled = false;
// 原生预览是系统窗口，永远压在 DOM 之上——任何一个弹层打开时都得先把它藏起来，
// 不然弹层被整块盖住（用户看到的是"设置界面打不开"）。这份名单是唯一的真相，
// MutationObserver 那边也用它，别再各写一份（`#import` 曾经是笔误——真实 id 是
// `#imp`，于是导入对话框好几个版本都没被掀帘过）。
const VEIL_LAYERS = ['#menu', '#submenu', '#submenu2', '#submenu3', '#submenu4',
                     '#submenu5', '#dlg', '#pick', '#add', '#edit', '#imp',
                     '#help', '#settings', '#conn', '#searchOverlay'];

function shellVeilSync() {
  const host = shellHost();
  if (!host || !preview.pane) return;
  const anyOpen = VEIL_LAYERS.some(s => {
    const el = $(s);
    return el && !el.hidden;
  });
  if (anyOpen === veiled) return;
  veiled = anyOpen;
  host.postMessage({ op: anyOpen ? 'preview.veil' : 'preview.unveil' });
}

// opts.up = 菜单向上长（底栏那种贴着屏幕底边的锚点用）
// 菜单是**一叠面板**：第 0 层是 #menu，往里每级子菜单占一个 #submenuN。
// 之所以要成叠：右键「标签 ›」要照「标签」视图那样逐级展开（根标签 → 悬停
// 展开子标签 → 再往下），单层子菜单表达不了层级。
const MENU_PANELS = ['#menu', '#submenu', '#submenu2', '#submenu3', '#submenu4', '#submenu5'];

// 一个 entry 可以有：
//   label / danger / hue / checked / fn / keep（点完不关菜单，原地重画）
//   sub: 数组或**生成器函数**（每次重画都重新取 state，勾选才跟得上）
function buildPanel(level, entries, opts = {}) {
  const el = $(MENU_PANELS[level]);
  if (!el) return null;
  el.innerHTML = '';
  const rebuild = () => buildPanel(level, entries, opts);
  (typeof entries === 'function' ? entries() : entries).forEach(e => {
    if (!e) return;
    if (e === '-') {
      el.appendChild(div('sep'));
      return;
    }
    const b = btn(e.danger ? 'danger' : '', '');
    if (e.hue != null) {
      const d = span('mdot');
      d.style.background = `hsl(${e.hue} 45% 55%)`;
      b.appendChild(d);
    }
    b.appendChild(span('mlabel', e.label));
    if (e.checked) b.appendChild(span('mcheck', '✓'));
    if (e.sub) {
      b.appendChild(span('marrow', '›'));
      const open = () => openPanel(level + 1, b, e.sub);
      b.addEventListener('mouseenter', open);
      // 有 fn 的父项：点自己就执行（"打上这个标签"），只有悬停才展开子级
      b.addEventListener('click', async () => {
        if (!e.fn) { open(); return; }
        if (!e.keep) {
          closeMenu();
          e.fn();
          return;
        }
        try { await e.fn(); } catch (err) { /* call() 已 toast */ }
        if (!el.hidden) rebuild();
      });
    } else {
      b.addEventListener('mouseenter', () => closeFrom(level + 1));
      b.addEventListener('click', async () => {
        if (!e.keep) {
          closeMenu();
          e.fn();
          return;
        }
        try { await e.fn(); } catch (err) { /* call() 已 toast */ }
        if (!el.hidden) rebuild();
      });
    }
    el.appendChild(b);
  });
  return el;
}

function openMenu(x, y, entries, opts = {}) {
  closeFrom(1);
  const m = buildPanel(0, entries, opts);
  m.hidden = false;
  m.style.left = '0px';
  m.style.top = '0px';
  const r = m.getBoundingClientRect();
  m.style.left = Math.min(x, innerWidth - r.width - 8) + 'px';
  m.style.top = opts.up
    ? Math.max(8, y - r.height) + 'px'
    : Math.min(y, innerHeight - r.height - 8) + 'px';
  shellVeilSync();
}

// 第 level 层子菜单，贴在 anchor 右边（右边放不下就翻到左边）
function openPanel(level, anchor, gen) {
  if (level >= MENU_PANELS.length) return;   // 太深就不再往里开（够用了）
  closeFrom(level);
  const host = anchor.parentElement;
  host.querySelectorAll('button.subopen').forEach(b => b.classList.remove('subopen'));
  anchor.classList.add('subopen');
  const s = buildPanel(level, gen);
  if (!s) return;
  s.hidden = false;
  const ar = anchor.getBoundingClientRect();
  s.style.left = '0px';
  s.style.top = '0px';
  const r = s.getBoundingClientRect();
  let lx = ar.right + 4;
  if (lx + r.width > innerWidth - 8) lx = ar.left - r.width - 4;
  s.style.left = Math.max(8, lx) + 'px';
  s.style.top = Math.max(8, Math.min(ar.top - 4, innerHeight - r.height - 8)) + 'px';
  shellVeilSync();
}

// 关掉第 level 层及更深的
function closeFrom(level) {
  for (let i = MENU_PANELS.length - 1; i >= level; i--) {
    const el = $(MENU_PANELS[i]);
    if (!el) continue;
    el.hidden = true;
    el.querySelectorAll('button.subopen').forEach(b => b.classList.remove('subopen'));
  }
  const up = $(MENU_PANELS[level - 1]);
  if (up) up.querySelectorAll('button.subopen').forEach(b => b.classList.remove('subopen'));
}

const closeSub = () => closeFrom(1);

function closeMenu() {
  closeFrom(0);
  shellVeilSync();
}

const menuOpen = () => MENU_PANELS.some(s => { const e = $(s); return e && !e.hidden; });
const inMenu = t => MENU_PANELS.some(s => t.closest && t.closest(s));

// ================================================================ api

async function call(op, params = {}, opts = {}) {
  let r;
  try {
    r = await fetch('/api/op', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ op, ...params }),
    });
  } catch (e) {
    showConn();
    throw e;
  }
  const j = await r.json();
  if (!j.ok) {
    if (!opts.silent) toast(j.error || '操作失败', true);   // 调用方自己处理错误时静音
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
    showConn();
    return;
  }
  hideConn();
  state.itemById = {};
  state.items.forEach(n => (state.itemById[n.id] = n));
  // v5：state.systems 不再下发（system 是纯内部的边挂靠点）；
  //     透镜栏就是 state.lenses 里那串标签 id
  state.lenses = state.lenses || [];
  state.childrenOf = {};
  state.edges.forEach(e => {
    (state.childrenOf[e.parent] = state.childrenOf[e.parent] || []).push(e.child);
  });

  if (ui.focus && !state.itemById[ui.focus]) ui.focus = null;
  if (ui.gfocus && !state.itemById[ui.gfocus]) ui.gfocus = null;

  await applyTagFilter();
  renderAll();
  prewarmLark();   // 池子里的飞书条目提前拉好，点它们时是"瞬间"打开
}

async function applyTagFilter() {
  if (!ui.ftags.length) {
    ui.fids = null;
    return;
  }
  try {
    const expr = ui.ftags.map(l => `"${l.replace(/"/g, '')}"`).join(' ');
    const r = await call('query', { expr });
    ui.fids = new Set(r.ids);
  } catch (e) {
    ui.ftags = [];
    ui.fids = null;
  }
}

function showConn() {
  $('#conn').hidden = false;
}
function hideConn() {
  $('#conn').hidden = true;
}

// ================================================================ render

function renderAll() {
  renderSide();
  renderPool();
  renderInspector();
  renderDatalist();
}

// -------- side: 透镜栏

function renderSide() {
  // v5：透镜就是标签本身，没有中间层——把标签拖进这一栏就是加一块透镜。
  const lensBox = $('#lensList');
  flipList(lensBox, () => {
    lensBox.innerHTML = '';
    // 「无」= 不收窄，看全部
    const none = div('lentry' + (state.active ? '' : ' active'));
    none.dataset.fid = '__none__';
    none.title = '不过滤：显示全部标签和条目';
    none.appendChild(ring());
    none.appendChild(mq('lname', '无'));
    none.addEventListener('click', () => activateLens(''));
    lensBox.appendChild(none);

    ctxLenses().forEach(f => {
      const row = div('lentry' + (f.id === state.active ? ' active' : ''));
      row.dataset.fid = f.id;
      const parts = lensParts(f);
      row.title = f.name + '\n包含 ' + parts.tags + ' 个标签 + ' + parts.items + ' 项'
          + '\n单击切换 · 右键改名 / 编辑包含项 / 删除 · 把条目拖进来也能加';
      row.appendChild(ring());
      row.appendChild(mq('lname', f.name));
      row.appendChild(div('rcount', String((f.members || []).length || '')));
      row.appendChild(btn('ghost micro rowmenu', '⋯', ev => {
        ev.stopPropagation();
        lensMenu(f, ev.clientX, ev.clientY);
      }));
      row.addEventListener('click', () => activateLens(f.id));
      row.addEventListener('contextmenu', ev => {
        ev.preventDefault();
        ev.stopPropagation();
        lensMenu(f, ev.clientX, ev.clientY);
      });
      wireLensReorder(row, f);
      wireLensRowDrop(row, f);
      lensBox.appendChild(row);
    });

    if (!ctxLenses().length) {
      const hint = div('lens-empty', '＋ 新建一个过滤器，或把条目拖到这儿');
      hint.dataset.fid = '__hint__';
      lensBox.appendChild(hint);
    }
  });
}

// 过滤器列表（按 store 里用户排的顺序）
function ctxLenses() {
  return state.lenses || [];
}

// 一个过滤器里标签 / 普通项各几个（给 title 用）
function lensParts(f) {
  let tags = 0, items = 0;
  (f.members || []).forEach(id => {
    const n = state.itemById[id];
    if (!n) return;
    n.kind === 'tag' ? tags++ : items++;
  });
  return { tags, items };
}

async function activateLens(id) {
  if ((state.active || '') === id) return;
  await call('lens.activate', { id });
  ui.vb = null;
  ui.gfocus = null;
  await refresh();
}

function lensMenu(f, x, y) {
  const mem = (f.members || []).map(id => state.itemById[id]).filter(Boolean);
  openMenu(x, y, [
    { label: '切换到它', fn: () => activateLens(f.id) },
    { label: '编辑包含项…', fn: () => editLens(f) },
    '-',
    { label: '改名', fn: async () => {
        const v = await askText('过滤器改名', { value: f.name });
        if (v == null || !v.trim()) return;
        await call('lens.rename', { id: f.id, name: v.trim() });
        await refresh();
      } },
    mem.length ? { label: '包含的项（点一下移出）', sub: () => mem.map(n => ({
        label: (n.kind === 'tag' ? '# ' : '· ') + n.label,
        hue: n.kind === 'tag' ? hueOf(n.label) : null,
        checked: true,
        keep: true,
        fn: async () => {
          await call('lens.delitem', { id: f.id, items: [n.id] });
          await refresh();
        },
      })) } : null,
    '-',
    { label: '删除这个过滤器', danger: true, fn: async () => {
        const yes = await askYes('删除过滤器「' + f.name + '」？',
            '只删过滤器本身；池子里的条目和标签关系都不动。');
        if (!yes) return;
        await call('lens.del', { id: f.id });
        await refresh();
      } },
  ].filter(Boolean));
}

// ---- 新建 / 编辑过滤器：起名 + 勾要包含的项 ----
// 列表按「标签」视图的层级排（根标签在前、逐级缩进），标签之后才是普通条目——
// 用户挑的时候脑子里是那棵树，列表就该长成那棵树。
let pickState = null;

// 标签按层级摊平：[{item, depth}]。多父标签只在第一次出现的位置列一次。
function tagTreeOrder() {
  const byId = {};
  state.items.forEach(t => { if (t.kind === 'tag') byId[t.id] = t; });
  const kids = {};
  const hasParent = new Set();
  state.edges.forEach(e => {
    if (!byId[e.child] || !byId[e.parent]) return;
    (kids[e.parent] = kids[e.parent] || []).push(e.child);
    hasParent.add(e.child);
  });
  const out = [];
  const seen = new Set();
  const walk = (id, depth) => {
    if (seen.has(id) || !byId[id]) return;
    seen.add(id);
    out.push({ item: byId[id], depth });
    (kids[id] || []).map(k => byId[k]).filter(Boolean)
        .sort((x, y) => x.label.localeCompare(y.label))
        .forEach(k => walk(k.id, depth + 1));
  };
  Object.values(byId).filter(t => !hasParent.has(t.id))
      .sort((x, y) => x.label.localeCompare(y.label))
      .forEach(t => walk(t.id, 0));
  Object.keys(byId).forEach(id => walk(id, 0));   // 成环的漏网之鱼兜底
  return out;
}

function openPick(opts) {
  return new Promise(resolve => {
    pickState = { resolve, sel: new Set(opts.members || []) };
    $('#pickTitle').textContent = opts.title;
    $('#pickName').value = opts.name || '';
    $('#pickSearch').value = '';
    $('#pick').hidden = false;
    renderPick();
    setTimeout(() => $('#pickName').focus(), 0);
  });
}

function renderPick() {
  if (!pickState) return;
  const box = $('#pickList');
  const q = $('#pickSearch').value.trim().toLowerCase();
  const hit = n => !q || (n.label + ' ' + (n.ref || '')).toLowerCase().includes(q);
  box.innerHTML = '';
  const line = (n, depth, isTag) => {
    const row = div('pickrow' + (pickState.sel.has(n.id) ? ' on' : ''));
    row.style.paddingLeft = (10 + depth * 14) + 'px';
    const cb = document.createElement('input');
    cb.type = 'checkbox';
    cb.checked = pickState.sel.has(n.id);
    cb.tabIndex = -1;
    row.appendChild(cb);
    if (isTag) {
      const d = span('mdot');
      d.style.background = 'hsl(' + hueOf(n.label) + ' 45% 55%)';
      row.appendChild(d);
    }
    row.appendChild(span('pickname', n.label));
    row.appendChild(span('spacer'));
    row.appendChild(span('pickkind', isTag ? '含它标记的一切' : kindOf(n.kind).t));
    row.addEventListener('click', ev => {
      ev.preventDefault();
      if (pickState.sel.has(n.id)) pickState.sel.delete(n.id);
      else pickState.sel.add(n.id);
      renderPick();
    });
    box.appendChild(row);
  };
  const tags = tagTreeOrder().filter(x => x.item && hit(x.item));
  tags.forEach(x => line(x.item, x.depth, true));
  const others = state.items.filter(n => n.kind !== 'tag' && hit(n)).sort(byOrder);
  if (tags.length && others.length) box.appendChild(div('picksep', '普通条目（只包含它自己）'));
  others.forEach(n => line(n, 0, false));
  if (!tags.length && !others.length) box.appendChild(div('hint', '　没有匹配的项。'));
  $('#pickCount').textContent = '已选 ' + pickState.sel.size + ' 项';
}

function closePick(val) {
  $('#pick').hidden = true;
  const st = pickState;
  pickState = null;
  if (st) st.resolve(val);
}

// 「确定」：名字空的话拿第一个选中项的名字兜底，别让人卡在必填上
function pickSubmit() {
  if (!pickState) return;
  const members = [...pickState.sel];
  let name = $('#pickName').value.trim();
  if (!name) {
    const first = members.map(id => state.itemById[id]).filter(Boolean)[0];
    name = first ? first.label : '过滤器';
  }
  closePick({ name, members });
}

async function newLens(preselect) {
  const r = await openPick({ title: '新建过滤器', name: '', members: preselect || [] });
  if (!r) return;
  const res = await call('lens.add', { name: r.name, items: r.members });
  await call('lens.activate', { id: res.id });
  ui.vb = null;
  await refresh();
  toast('过滤器「' + r.name + '」已建好（' + r.members.length + ' 项）');
}

async function editLens(f) {
  const r = await openPick({ title: '编辑过滤器', name: f.name, members: f.members || [] });
  if (!r) return;
  if (r.name !== f.name) await call('lens.rename', { id: f.id, name: r.name });
  const was = new Set(f.members || []);
  const now = new Set(r.members);
  const add = r.members.filter(x => !was.has(x));
  const del = [...was].filter(x => !now.has(x));
  if (add.length) await call('lens.additem', { id: f.id, items: add });
  if (del.length) await call('lens.delitem', { id: f.id, items: del });
  ui.vb = null;
  await refresh();
}

// ================================================================ 工作区（文件夹视图）
// 「打开文件夹」= VSCode 那套：选一个目录当工作区，下面这棵树**实时**照着文件
// 系统画。服务端只提供一个无状态的 `fs.list`（一次一层），所以：
//   · 展开是按需的（挂个大仓库不会一次读几万个文件）；
//   · 「实时」靠前端轮询（2.5s，只在文件夹视图可见时跑）——服务端零后台线程
//     那条不变量不破。
const fsCache = new Map();    // 目录路径 -> {entries, at}
let fsTimer = 0;

// 路径一律**归一成反斜杠**：混着写会让 ui.fsOpen 的 Set 查不中（同一个目录两种
// 写法算两个 key），展开状态就变成「点了没反应」。
const fsNorm = p => (p || '').replace(/[/\\]+/g, '\\').replace(/\\+$/, '');
const fsJoin = (dir, name) => fsNorm(dir) + '\\' + name;
const fsBase = p => (p || '').replace(/[\\/]+$/, '').split(/[\\/]/).pop() || p;

async function fsList(dir, force) {
  const hit = fsCache.get(dir);
  if (hit && !force) return hit.entries;
  try {
    const r = await call('fs.list', { path: dir }, { silent: true });
    const entries = (r.entries || []).sort((a, b) =>
        (b.dir - a.dir) || a.name.localeCompare(b.name, 'zh'));
    fsCache.set(dir, { entries, at: Date.now() });
    return entries;
  } catch (e) {
    fsCache.set(dir, { entries: null, at: Date.now(), err: e.message });
    return null;
  }
}

function saveFsOpen() {
  localStorage.setItem('tl.fsopen', JSON.stringify([...ui.fsOpen]));
}

async function openWorkspace(path0) {
  const path = fsNorm(path0);
  ui.ws = path;
  localStorage.setItem('tl.ws', path);
  fsCache.clear();
  ui.fsOpen = new Set([path]);
  saveFsOpen();
  ui.view = 'fs';
  localStorage.setItem('tl.view', 'fs');
  await fsList(path, true);
  renderPool();
  toast('工作区：' + path);
}

async function pickWorkspace() {
  toast('选择文件夹…（对话框可能在别的窗口后面）');
  try {
    const r = await call('fs.pick', { start: ui.ws });
    if (r.path) await openWorkspace(r.path);
  } catch (e) { /* call() 已 toast */ }
}

// 文件系统条目 -> 一行
function fsRow(dir, e, depth) {
  const full = fsJoin(dir, e.name);
  const isOpen = ui.fsOpen.has(full);
  const row = div('prow fsrow ' + (e.dir ? 'kd-dir' : kindOf(guessKind(e.name)).cls) +
      (ui.focus === 'fs:' + full ? ' focus' : ''));
  row.dataset.fid = 'fs:' + full;
  row.dataset.path = full;
  row.style.paddingLeft = (6 + depth * 13) + 'px';
  row.title = full + (e.dir ? '' : '\n' + fmtBytes(e.size)) +
      '\n单击' + (e.dir ? '展开/收起' : '选中（双击用系统方式打开）') + ' · 右键菜单';
  if (e.dir) {
    const c = span('fschev', '›');
    if (isOpen) c.classList.add('open');
    row.appendChild(c);
  } else {
    row.appendChild(ring());
  }
  row.appendChild(mq('pname', e.name));
  row.addEventListener('click', async () => {
    if (e.dir) {
      isOpen ? ui.fsOpen.delete(full) : ui.fsOpen.add(full);
      saveFsOpen();
      if (!isOpen) await fsList(full);
      renderPool();
      return;
    }
    showFsFile(full, e);
  });
  row.addEventListener('dblclick', () => call('sh.run', { exe: full }).catch(() => {}));
  row.addEventListener('contextmenu', ev => {
    ev.preventDefault();
    ev.stopPropagation();
    openMenu(ev.clientX, ev.clientY, fsMenu(dir, e, full));
  });
  return row;
}

// 按扩展名猜个 kind，纯粹为了给行首那个圈上色
function guessKind(name) {
  const ext = (name.split('.').pop() || '').toLowerCase();
  if (['png', 'jpg', 'jpeg', 'gif', 'webp', 'bmp', 'svg'].includes(ext)) return 'image';
  if (['md', 'txt', 'log', 'json', 'yaml', 'yml', 'ini', 'cfg'].includes(ext)) return 'text';
  return 'file';
}

function fsMenu(dir, e, full) {
  return [
    { label: e.dir ? '在资源管理器里打开' : '用系统默认方式打开',
      fn: () => call('sh.run', { exe: full }).catch(() => {}) },
    { label: '复制路径', fn: async () => {
        try { await navigator.clipboard.writeText(full); toast('已复制'); }
        catch (err) { toast('复制失败', true); }
      } },
    '-',
    { label: '收进池子', fn: async () => {
        const r = await call('item.add', { label: e.name, ref: full,
                                           kind: e.dir ? 'file' : guessKind(e.name) === 'image'
                                                 ? 'file' : 'file' });
        await refresh();
        if (r.id) focusItem(r.id);
        toast('已收进池子（可以打标签了）');
      } },
    '-',
    ...(e.dir ? [{ label: '把这里设为工作区', fn: () => openWorkspace(full) }] : []),
    { label: '在这儿开终端', fn: () => openTerminal(e.dir ? full : dir) },
    { label: '在这儿开 Claude Code', fn: () => runClaude(e.dir ? full : dir) },
  ].filter(Boolean);
}

// 文件被选中：右边给一张信息卡（本地文件进不了原生预览，那玩意只认 http(s)）
function showFsFile(full, e) {
  ui.focus = 'fs:' + full;
  shellSync(null);
  showView('viewInfo');
  const box = $('#insInfo');
  box.innerHTML = '';
  box.appendChild(div('doc-title', e.name));
  box.appendChild(div('doc-sub', full));
  const rows = div('');
  rows.appendChild(div('hint', e.dir ? '文件夹' : fmtBytes(e.size)));
  box.appendChild(rows);
  const row = div('row');
  row.appendChild(btn('mini primary', '打开', () => call('sh.run', { exe: full }).catch(() => {})));
  row.appendChild(btn('mini', '收进池子', async () => {
    const r = await call('item.add', { label: e.name, ref: full, kind: 'file' });
    await refresh();
    if (r.id) focusItem(r.id);
  }));
  row.appendChild(btn('mini', '在这儿开终端',
      () => openTerminal(full.replace(/[\\/][^\\/]*$/, ''))));
  box.appendChild(row);
  renderPoolMarks();
}

// 只更新选中高亮，不重建列表（重建会把展开状态和滚动位置抖一下）
function renderPoolMarks() {
  document.querySelectorAll('#poolList .fsrow').forEach(r =>
      r.classList.toggle('focus', ui.focus === r.dataset.fid));
}

function renderFs(box) {
  if (!ui.ws) {
    const empty = div('fs-empty');
    empty.appendChild(div('serif', '还没有打开文件夹'));
    empty.appendChild(div('hint', '菜单 →「打开文件夹…」，或者点下面这个按钮。'));
    const row = div('row center');
    row.appendChild(btn('mini primary', '打开文件夹…', pickWorkspace));
    empty.appendChild(row);
    box.appendChild(empty);
    return;
  }
  const head = div('fs-root');
  head.appendChild(mq('fs-rootname', fsBase(ui.ws)));
  head.appendChild(span('spacer'));
  head.appendChild(btn('ghost micro', '↻', () => refreshFs(true), '重新读一遍'));
  head.appendChild(btn('ghost micro', '⋯', ev => {
    ev.stopPropagation();
    openMenu(ev.clientX, ev.clientY, wsMenu());
  }));
  head.title = ui.ws;
  box.appendChild(head);

  const q = ui.ftext.trim().toLowerCase();
  const walk = (dir, depth) => {
    const hit = fsCache.get(dir);
    if (!hit) {
      fsList(dir).then(() => renderPool());
      box.appendChild(div('hint fsload', '　读取中…'));
      return;
    }
    if (!hit.entries) {
      box.appendChild(div('hint', '　读不到：' + (hit.err || '未知错误')));
      return;
    }
    hit.entries.forEach(e => {
      if (q && !e.dir && !e.name.toLowerCase().includes(q)) return;
      box.appendChild(fsRow(dir, e, depth));
      if (e.dir && ui.fsOpen.has(fsJoin(dir, e.name))) walk(fsJoin(dir, e.name), depth + 1);
    });
  };
  walk(ui.ws, 0);
}

// 轮询：只在文件夹视图可见时跑，把展开着的目录重读一遍，内容变了才重画
async function refreshFs(force) {
  if (!ui.ws || ui.view !== 'fs') return;
  const dirs = [...ui.fsOpen].filter(d => d === ui.ws || d.startsWith(ui.ws));
  let changed = false;
  for (const d of dirs) {
    const before = JSON.stringify((fsCache.get(d) || {}).entries || null);
    await fsList(d, true);
    if (JSON.stringify((fsCache.get(d) || {}).entries || null) !== before) changed = true;
  }
  if (changed || force) renderPool();
}

function startFsPoll() {
  clearInterval(fsTimer);
  fsTimer = setInterval(() => {
    if (ui.view === 'fs' && ui.ws && !document.hidden) refreshFs(false);
  }, 2500);
}

// 工作区菜单（也进顶栏那个 ☰）
function wsMenu() {
  return [
    { label: '打开文件夹…', fn: pickWorkspace },
    ui.ws ? { label: '在资源管理器里打开', fn: () => call('sh.run', { exe: ui.ws }).catch(() => {}) } : null,
    ui.ws ? { label: '重新读一遍', fn: () => refreshFs(true) } : null,
    '-',
    { label: '在工作区开终端（Ctrl+`）', fn: () => openTerminal() },
    { label: '在工作区开 Claude Code', fn: () => runClaude() },
    { label: 'cc-switch（切 Claude 配置）', fn: () => runCcSwitch() },
    ui.ws ? '-' : null,
    ui.ws ? { label: '关掉工作区', danger: true, fn: async () => {
        ui.ws = '';
        localStorage.removeItem('tl.ws');
        fsCache.clear();
        renderPool();
      } } : null,
  ].filter(Boolean);
}

// ---- 起外部程序（终端 / Claude Code / cc-switch）----
// 一律带上**工作区目录**当 cwd —— 这才是"集成"的实际意义：开出来就在你正在
// 整理的那个仓库里。每个都有 fallback 链，最后失败时 toast 说清是什么没找到。

// Windows Terminal 没装就退到 PowerShell，再退到 cmd
async function openTerminal(cwd) {
  const dir = cwd || ui.ws;
  if (!dir) {
    toast('先打开一个文件夹（菜单 →「打开文件夹…」）', true);
    return;
  }
  for (const [exe, args] of [['wt.exe', '-d "' + dir + '"'], ['powershell.exe', ''],
                             ['cmd.exe', '']]) {
    try {
      await call('sh.run', { exe, args, cwd: dir }, { silent: true });
      return;
    } catch (e) { /* 下一个 */ }
  }
  toast('起不来终端（wt / powershell / cmd 都试过了）', true);
}

// MSIX（应用商店/桌面版）应用：exe 在 WindowsApps 下，按路径起会被系统拒，
// 得走 explorer 的 AppsFolder 壳命名空间。
const runAumid = aumid =>
    call('sh.run', { exe: 'explorer.exe', args: 'shell:AppsFolder\\' + aumid }, { silent: true });

// Claude Code。**优先 CLI**：有 `claude` 就在工作区的终端里跑，那才是真的"在这个
// 目录里开"。这台机器上没装 CLI，退到 MSIX 桌面版（它自己管项目目录，带不了 cwd）。
async function runClaude(cwd) {
  const dir = cwd || ui.ws;
  if (dir) {
    for (const [exe, args] of [['wt.exe', '-d "' + dir + '" cmd /k claude'],
                               ['powershell.exe', '-NoExit -Command claude']]) {
      try {
        await call('sh.run', { exe, args, cwd: dir }, { silent: true });
        toast('Claude Code 已在工作区打开');
        return;
      } catch (e) { /* 下一个 */ }
    }
  }
  try {
    await runAumid('Claude_pzs8sxrjxfjjc!Claude');
    toast(dir ? 'Claude Code 桌面版已打开（桌面版自己管项目目录，带不了工作区）'
              : 'Claude Code 桌面版已打开');
  } catch (e) {
    toast('起不来 Claude Code：没找到 `claude` 命令，桌面版也没起来', true);
  }
}

// cc-switch：桌面应用。PATH 里没有，所以按已知安装路径 + AUMID 两条都试。
async function runCcSwitch() {
  const custom = localStorage.getItem('tl.ccswitch') || '';
  const tries = [custom, 'cc-switch.exe',
                 '%LOCALAPPDATA%\Programs\CC Switch\cc-switch.exe'].filter(Boolean);
  for (const exe of tries) {
    try {
      await call('sh.run', { exe, cwd: ui.ws || '' }, { silent: true });
      toast('cc-switch 已打开');
      return;
    } catch (e) { /* 下一个 */ }
  }
  try {
    await runAumid('com.ccswitch.desktop');
    toast('cc-switch 已打开');
  } catch (e) {
    toast('没找到 cc-switch。装好后在设置里填一下它的完整路径也行', true);
  }
}

// -------- pool（CCD 会话行样式）

function matchText(n) {
  const q = ui.ftext.trim().toLowerCase();
  if (!q) return true;
  const meta = Object.values(n.meta || {}).join('\n');
  return (n.label + '\n' + n.ref + '\n' + n.note + '\n' + meta + '\n' +
    kindOf(n.kind).t).toLowerCase().includes(q);
}

// ---------------------------------------------------------------- 透镜取景
// v6：透镜是**过滤器**——一组用户挑进来的项。范围分两层，别混：
//   inc（包含）  挑中的项本身；挑中的**标签**再把它标记的一切带进来（整棵子树）
//   struct（只画）inc 里那些东西的**祖先标签**——为了让人看见层级，
//                 但绝不因此把祖先的其他孩子也带进来
// 「无」= 不过滤，全都要。关系本身是全局唯一的一套，过滤只是少画一些，不改数据。
let scopeCache = { sig: '', v: null };

function activeLens() {
  if (!state || !state.active) return null;
  return (state.lenses || []).find(f => f.id === state.active) || null;
}

function scopeOf() {
  const f = activeLens();
  if (!f) return null;
  const sig = f.id + '|' + (f.members || []).join(',') + '|' +
      state.edges.length + '|' + state.items.length;
  if (scopeCache.sig === sig) return scopeCache.v;
  const inc = new Set();
  (f.members || []).forEach(id => {
    const n = state.itemById[id];
    if (!n) return;
    inc.add(id);
    if (n.kind === 'tag') descOf(id).forEach(x => inc.add(x));   // 标签 = 它标记的一切
  });
  const struct = new Set();
  inc.forEach(id => ((state.itemById[id] || {}).effective || []).forEach(t => {
    if (!inc.has(t)) struct.add(t);
  }));
  const v = { inc, struct, all: new Set([...inc, ...struct]) };
  scopeCache = { sig, v };
  return v;
}

// 画得出来（含只为层级而画的祖先标签）
const inScope = id => {
  const s = scopeOf();
  return !s || s.all.has(id);
};
// 真的"被包含"（列表里该出现的内容）
const inScopeContent = id => {
  const s = scopeOf();
  return !s || s.inc.has(id);
};
// 只是为了显示层级才画出来的祖先标签——它底下别的孩子不该跟着进来
const scopeStructOnly = id => {
  const s = scopeOf();
  return !!s && s.struct.has(id);
};

// 平铺 = 池子里被包含的一切，**标签也在里面**（v2.15 起没有「平铺含标签」开关了：
// 标签本来就是条目，藏一半反而让人找不到）
function visibleItems() {
  let rows = state.items.filter(n => inScopeContent(n.id));
  rows.sort(byOrder);   // 拖过顺序的按 meta.ord，没拖过的还是创建时间倒序
  if (ui.fids) rows = rows.filter(n => ui.fids.has(n.id));
  return rows.filter(matchText);
}

function renderPool() {
  document.querySelectorAll('#viewSeg button').forEach(b =>
    b.classList.toggle('on', b.dataset.view === ui.view));

  const fr = $('#tagFilterRow');
  fr.innerHTML = '';
  ui.ftags.forEach(l => fr.appendChild(tagChip(l, {
    on: true,
    onRemove: () => toggleTagFilter(l),
    removeTitle: '取消这个筛选',
  })));

  // 「链路图」页签：图就地顶掉池子列表，占满侧栏剩余高度当导航用
  const dag = ui.view === 'dag';
  $('#side').classList.toggle('dagmode', dag);
  $('#graphWrap').hidden = !dag;
  $('#poolWrap').hidden = dag;
  if (dag) {
    renderGraph();
    return;
  }

  const box = $('#poolList');
  box.classList.toggle('indent', ui.view === 'flat');   // 平铺条目也是「池子」的展开项，一样缩进
  $('#poolEmpty').hidden = state.items.length > 0 || ui.view === 'fs';

  flipList(box, () => {
    box.innerHTML = '';
    if (ui.view === 'fs') renderFs(box);
    else if (ui.view === 'tree') renderTree(box);
    else visibleItems().forEach(n => box.appendChild(itemRow(n, n.id)));
  });
}

function renderTree(box) {
  // 过滤器（v6）：画得出来的标签 = 被包含的 + 只为层级而画的祖先；条目只画**被包含**的。
  // 关键区别：祖先标签画出来，但它底下**没被包含**的孩子一个都不进来。
  const tags = state.items.filter(n => n.kind === 'tag' && inScope(n.id));
  const tagIds = new Set(tags.map(n => n.id));
  const tagParents = {}, tagKids = {}, tagItems = {};
  state.edges.forEach(e => {
    if (!inScope(e.parent)) return;             // 父端画不出来，这条边就没处挂
    if (tagIds.has(e.child)) {
      if (!inScope(e.child)) return;
      (tagParents[e.child] = tagParents[e.child] || []).push(e.parent);
      (tagKids[e.parent] = tagKids[e.parent] || []).push(e.child);
    } else if (inScopeContent(e.child)) {       // 条目：只有被包含的才摆进来
      (tagItems[e.parent] = tagItems[e.parent] || []).push(e.child);
    }
  });
  const roots = tags.filter(t => !(tagParents[t.id] || []).length)
    .sort((a, b) => a.label.localeCompare(b.label));

  if (!ui.expandedInit) {
    roots.forEach(t => ui.expanded.add(t.id));
    ui.expandedInit = true;
  }

  const filtering = !!ui.ftext.trim() || !!ui.fids;
  const itemVisible = id => {
    const n = state.itemById[id];
    if (!n) return false;
    if (ui.fids && !ui.fids.has(id)) return false;
    return matchText(n);
  };
  const memo = {};
  const subtreeAlive = tid => {
    if (tid in memo) return memo[tid];
    memo[tid] = true;
    const items = (tagItems[tid] || []).filter(itemVisible);
    const kids = (tagKids[tid] || []).filter(subtreeAlive);
    return (memo[tid] = !filtering || items.length > 0 || kids.length > 0 ||
      matchText(state.itemById[tid]));
  };

  // 嵌套结构：组行 + .gkids 子层容器（grid 折叠 tween；缩进由容器 padding 逐层叠加）
  const walk = (t, parentBox, key, up) => {
    if (!subtreeAlive(t.id)) return;
    const open = filtering || ui.expanded.has(t.id);
    const wrap = div('gwrap');
    wrap.dataset.fid = key;
    const kids = div('gkids' + (open ? '' : ' closed'));
    const kidsIn = div('gkids-in');
    kids.appendChild(kidsIn);
    wrap.appendChild(tagGroupRow(t, open, (tagItems[t.id] || []).length, kids, up));
    wrap.appendChild(kids);
    (tagKids[t.id] || [])
      .map(id => state.itemById[id])
      .filter(Boolean)
      .sort((a, b) => a.label.localeCompare(b.label))
      .forEach(k => walk(k, kidsIn, key + '/' + k.id, t.id));
    (tagItems[t.id] || [])
      .filter(itemVisible)
      .map(id => state.itemById[id])
      .sort(byOrder)   // 拖过顺序的按 meta.ord
      .forEach(n => kidsIn.appendChild(itemRow(n, key + '/' + n.id, t.id)));
    parentBox.appendChild(wrap);
  };
  roots.forEach(t => walk(t, box, 'g:' + t.id, ''));

  // 「未打标签」：被包含、但一个标签都没挂的条目（过滤器里直接挑进来的普通项
  // 如果本来就没标签，就落在这一节；有标签的会挂在它的标签底下）
  const untagged = state.items.filter(n =>
    n.kind !== 'tag' && !n.tags.length && inScopeContent(n.id) && itemVisible(n.id));
  if (untagged.length) {
    const sec = div('tree-sec', '未打标签');
    sec.dataset.fid = 'sec:untag';
    box.appendChild(sec);
    const uin = div('u-in');
    uin.dataset.fid = 'sec:untag-box';
    untagged.sort((a, b) => b.created - a.created)
      .forEach(n => uin.appendChild(itemRow(n, 'u:' + n.id)));
    box.appendChild(uin);
  }
  if (!roots.length && !untagged.length)
    box.appendChild(div('hint', activeLens() ? '　这个过滤器里没有东西。' : '　还没有标签。'));
}

function tagGroupRow(t, open, directCount, kidsEl, parentTag) {
  const row = div('grow' + (open ? ' open' : '') +
    (scopeStructOnly(t.id) ? ' structonly' : '') +   // 只为层级画出来，不在过滤器里
    (ui.ftags.includes(t.label) ? ' filteron' : ''));
  row.dataset.tag = t.id;
  row.dataset.id = t.id;
  if (parentTag) row.dataset.from = parentTag;
  row.title = t.label + '\n单击展开/收起 · 右键菜单 · 把条目拖到这儿 = 改挂到它下面';
  wireTagDrop(row, t);
  wireRowDragSource(row, t);   // 标签行自己也能拖：进透镜栏 = 当透镜，落到别的标签 = 改挂
  row.title += DRAG_TAG_HINT;
  row.appendChild(mq('gname', t.label));
  row.appendChild(chev());
  row.appendChild(span('spacer'));
  row.appendChild(span('gcount', directCount ? String(directCount) : ''));
  row.appendChild(btn('ghost micro rowmenu', '⋯', ev => {
    ev.stopPropagation();
    tagMenu(t, ev.clientX, ev.clientY);
  }));
  row.addEventListener('click', () => {
    const willOpen = !ui.expanded.has(t.id);
    willOpen ? ui.expanded.add(t.id) : ui.expanded.delete(t.id);
    if (ui.ftext.trim() || ui.fids) return;   // 过滤中强制全开，只记状态
    row.classList.toggle('open', willOpen);   // 不重建，直接让 grid tween 播
    kidsEl.classList.toggle('closed', !willOpen);
  });
  row.addEventListener('contextmenu', ev => {
    ev.preventDefault();
    tagMenu(t, ev.clientX, ev.clientY);
  });
  return row;
}

function rowMeta(n) {
  const meta = n.meta || {};
  switch (n.kind) {
    case 'lark-task': return meta.due ? meta.due.slice(5) : kindOf(n.kind).t;
    case 'lark-event': return meta.date || kindOf(n.kind).t;
    case 'lark-msg': return meta.sender || kindOf(n.kind).t;
    default: return kindOf(n.kind).t;
  }
}

function rowTitle(n) {
  const meta = n.meta || {};
  const bits = [kindOf(n.kind).t + ' · ' + n.label];
  if (n.kind === 'text' && n.note) bits[0] = '文字 · ' + n.note.split('\n')[0];
  if (n.ref) bits.push(n.ref);
  for (const k of ['due', 'start', 'organizer', 'chat', 'time'])
    if (meta[k]) bits.push((k === 'due' ? '截止 ' : '') + meta[k]);
  if (n.tags.length) bits.push('标签: ' + n.tags.map(labelOf).join(', '));
  bits.push('单击选中 · 双击打开 · 右键菜单');
  return bits.join('\n');
}

// parentTag：这一行是画在哪个标签组里的（树视图才有）。拖动改挂时要知道
// 「从哪个标签拖走的」，才能把旧边删掉。
function itemRow(n, fid, parentTag) {
  const row = div('prow ' + kindOf(n.kind).cls + (ui.focus === n.id ? ' focus' : ''));
  row.dataset.id = n.id;
  if (fid) row.dataset.fid = fid;
  if (parentTag) row.dataset.from = parentTag;
  row.title = rowTitle(n);
  if (n.kind === 'tag') {
    // 标签行（平铺视图里也列标签了）：拖东西上来 = 打上这个标签，而不是调顺序。
    // 只挂"源"那一半的拖拽，落点交给 wireTagDrop，两套 dragover 会互相抢。
    wireRowDragSource(row, n);
    wireTagDrop(row, n);
    row.title += DRAG_TAG_HINT;
  } else {
    wireRowDrag(row, n);
  }

  // 左端：CCD 式空心圈（类型色；过期任务红圈）
  const overdue = n.kind === 'lark-task' && (n.meta || {}).due && n.meta.due < todayStr();
  row.appendChild(ring(overdue ? 'over' : ''));

  if (n.kind === 'image' && n.ref) {
    const img = document.createElement('img');
    img.className = 'pthumb';
    img.src = '/' + n.ref.replace(/^\//, '');
    img.alt = '';
    row.appendChild(img);
  }

  const label = n.kind === 'text' ? (n.note || n.label).split('\n')[0]
    : n.kind === 'url' && n.label === n.ref ? urlBrief(n.ref)
    : n.label;
  row.appendChild(mq('plabel', label));
  row.appendChild(span('pmeta', rowMeta(n)));
  row.appendChild(btn('ghost micro rowmenu', '⋯', ev => {
    ev.stopPropagation();
    openMenu(ev.clientX, ev.clientY, itemMenu(n));
  }, '操作'));

  row.addEventListener('click', () => {
    ui.focus = ui.focus === n.id ? null : n.id;
    reflectFocus();
    renderInspector();
  });
  row.addEventListener('dblclick', () => openItem(n));
  row.addEventListener('contextmenu', ev => {
    ev.preventDefault();
    openMenu(ev.clientX, ev.clientY, itemMenu(n));
  });
  return row;
}

// ---------------------------------------------------------------- 列表拖拽
// 「标签」视图：拖到标签组行 = 改挂到那个标签底下（按住 Ctrl = 再挂一份，
//   原来的标签不动）；拖到两行之间 = 调顺序。
// 「平铺」视图：只调顺序。
// 顺序存 item 的 meta.ord（间隔 1024，插入取中值），后端有现成的
// item.setmeta（合并语义，不会连坐清掉飞书条目的 chatId 之类）。
const ORD_GAP = 1024;
let dragItem = null;     // 正在拖的条目 id
let dragLens = null;     // 正在拖的透镜（标签 id），透镜栏内调顺序用
let dragFrom = '';       // 从哪个标签组里拖出来的（树视图）

const ordOf = n => {
  const v = parseFloat((n.meta || {}).ord);
  return Number.isFinite(v) ? v : NaN;
};

// 排序：有 ord 的按 ord 在前，没有的退回原来的「创建时间倒序」
function byOrder(a, b) {
  const oa = ordOf(a), ob = ordOf(b);
  if (Number.isFinite(oa) && Number.isFinite(ob)) return oa - ob;
  if (Number.isFinite(oa)) return -1;
  if (Number.isFinite(ob)) return 1;
  return (b.created - a.created) || (a.label > b.label ? 1 : -1);
}

// 跟着指针走的小提示条（照 CC desktop 的「Move to …」）：光有落点线看不出
// 要落到哪个标签底下，尤其树视图里组行离指针很远的时候。
function dragTip(text) {
  let t = $('#dragTip');
  if (!t) {
    t = div('');
    t.id = 'dragTip';
    document.body.appendChild(t);
  }
  if (text == null) {
    t.hidden = true;
    return;
  }
  t.textContent = text;
  t.hidden = false;
}

function moveDragTip(x, y) {
  const t = $('#dragTip');
  if (!t || t.hidden) return;
  const w = t.offsetWidth, h = t.offsetHeight;
  t.style.left = Math.min(x + 14, innerWidth - w - 8) + 'px';
  t.style.top = Math.min(y + 16, innerHeight - h - 8) + 'px';
}

// 标签行拖起来能干什么——挂在 title 后面，鼠标停一下就看得到
const DRAG_TAG_HINT = '\n拖进「透镜」栏 = 拿它当透镜 · 拖到别的标签上 = 改挂到它下面';

// 拖的**源**那一半。标签行只要这一半：标签之间没有"顺序"可调（按名排的），
// 落在标签行上一律是「改挂」，那是 wireTagDrop 的活。
function wireRowDragSource(row, n) {
  row.draggable = true;
  row.addEventListener('dragstart', ev => {
    ev.stopPropagation();
    dragItem = n.id;
    dragFrom = row.dataset.from || '';
    ev.dataTransfer.effectAllowed = 'copyMove';
    ev.dataTransfer.setData('text/plain', n.id);
    // 系统那张半透明行截图很糊，换成一张干净的空图，全靠我们自己的提示条
    if (ev.dataTransfer.setDragImage) {
      const ghost = div('dragghost', n.label.length > 24 ? n.label.slice(0, 24) + '…' : n.label);
      document.body.appendChild(ghost);
      ev.dataTransfer.setDragImage(ghost, 12, 12);
      setTimeout(() => ghost.remove(), 0);
    }
    document.body.classList.add('dragging');
    row.classList.add('dragsrc');
    dragTip(n.kind === 'tag' ? '拖进透镜栏 = 当透镜，拖到别的标签上 = 改挂'
        : ui.view === 'tree' ? '拖到标签上改挂，拖到行之间调顺序' : '拖到别的行上调顺序');
  });
  row.addEventListener('dragend', () => {
    dragItem = null;
    dragFrom = '';
    document.body.classList.remove('dragging');
    row.classList.remove('dragsrc');
    clearDropMarks();
    dragTip(null);
  });
}

function wireRowDrag(row, n) {
  wireRowDragSource(row, n);
  // 落在别的条目行上 = 插到它前面/后面（看指针在这一行的上半还是下半）。
  // **不画线**：在落点插一条会长高的空位（照 CC desktop），让人看到"这一项会
  // 落进这个位置"，而不是猜一条细线的含义。
  row.addEventListener('dragover', ev => {
    if (!dragItem || dragItem === n.id) return;
    ev.preventDefault();
    ev.dataTransfer.dropEffect = 'move';
    const r = row.getBoundingClientRect();
    const after = ev.clientY > r.top + r.height / 2;
    showDropSlot(row, after);
    dragTip('移到这里');
  });
  row.addEventListener('drop', async ev => {
    if (!dragItem || dragItem === n.id) return;
    ev.preventDefault();
    ev.stopPropagation();
    const after = dropSlotAfter;
    const moving = dragItem;
    clearDropMarks();
    await reorderInto(moving, n.id, after);
  });
}

// tag 的全部后代（边是 child→parent，childrenOf[父] 给出直接子）
function descOf(id) {
  const out = new Set();
  const stack = [...(state.childrenOf[id] || [])];
  while (stack.length) {
    const x = stack.pop();
    if (out.has(x)) continue;
    out.add(x);
    (state.childrenOf[x] || []).forEach(y => stack.push(y));
  }
  return out;
}

// 拖着的东西能不能落进标签 t：标签落进自己的后代会成环，库层会拒（这里先拦，
// 免得用户拖半天才吃一个红 toast）
function dropRefusal(t) {
  if (!dragItem || dragItem === t.id) return '就是它自己';
  const n = state.itemById[dragItem];
  if (n && n.kind === 'tag' && descOf(dragItem).has(t.id))
    return `不能把「${n.label}」挂到自己的子标签下`;
  return '';
}

function wireTagDrop(row, t) {
  row.addEventListener('dragover', ev => {
    if (!dragItem || dragItem === t.id) return;
    ev.preventDefault();
    const bad = dropRefusal(t);
    ev.dataTransfer.dropEffect = bad ? 'none' : ev.ctrlKey ? 'copy' : 'move';
    hideDropSlot();
    row.classList.toggle('dropinto', !bad);
    row.classList.toggle('dropbad', !!bad);
    // 悬在标签上时**整组加深**（照 CC desktop）：一眼看出要落进哪一组
    const wrap = row.closest('.gwrap');
    if (wrap && !bad) wrap.classList.add('dropgroup');
    dragTip(bad || (ev.ctrlKey ? '再挂一份到「' : '移到「') + t.label + '」下');
  });
  row.addEventListener('drop', async ev => {
    if (!dragItem || dragItem === t.id) return;
    ev.preventDefault();
    ev.stopPropagation();
    const moving = dragItem;
    const from = dragFrom;
    const copy = ev.ctrlKey;
    const bad = dropRefusal(t);
    clearDropMarks();
    if (bad) {
      toast(bad, true);
      return;
    }
    // **顺序很重要**：拖动是"移动"，先摘掉旧标签再打新的。
    // 反过来（先打新的）会撞上 v6 的父子互斥规则：拖到上级标签上会被直接拒，
    // 拖到下级标签上则新标签把旧边顺手删了、随后的 edge.del 抛「边不存在」，
    // 异常被吞掉连 refresh 都不跑 —— 用户看到的就是"拖了没反应"（v2.16 的 bug）。
    const moveOut = !copy && from && from !== t.id;
    try {
      if (moveOut) await call('edge.del', { child: moving, parent: from }, { silent: true });
    } catch (e) { /* 那条边可能本来就没了，不影响下一步 */ }
    try {
      const r = await call('tag.apply', { items: [moving], label: t.label });
      if (!r.applied && (r.errors || []).length) {
        // 打不上就把旧标签还回去，别让一次失败的拖动把标签弄丢
        if (moveOut) {
          const back = labelOf(from);
          if (back) await call('tag.apply', { items: [moving], label: back }, { silent: true })
              .catch(() => {});
        }
        toast(r.errors[0], true);
        await refresh();
        return;
      }
      toast(copy ? `已再挂一份到「${t.label}」` : `已改挂到「${t.label}」`);
      await refresh();
    } catch (e) {
      await refresh();   /* call() 已经 toast 过；界面也得跟上真实状态 */
    }
  });
}

// 落点空位（照 CC desktop：被插入的地方**空开一格**，腾出位置给拖着的那一项）。
// 只在落点真的变了才搬，否则 dragover 每帧都触发一次动画会一直抖。
let dropSlotKey = '';
let dropSlotAfter = false;

function showDropSlot(row, after) {
  const key = row.dataset.id + (after ? 'a' : 'b');
  document.querySelectorAll('.grow.dropinto, .grow.dropbad, .gwrap.dropgroup')
      .forEach(el => el.classList.remove('dropinto', 'dropbad', 'dropgroup'));
  if (dropSlotKey === key) return;
  dropSlotKey = key;
  dropSlotAfter = after;
  let slot = $('#dropSlot');
  if (!slot) {
    slot = div('dropslot');
    slot.id = 'dropSlot';
  }
  slot.classList.remove('grow-in');
  if (after) row.after(slot);
  else row.before(slot);
  void slot.offsetWidth;          // 强制回流，动画才会重播
  slot.classList.add('grow-in');
}

function hideDropSlot() {
  dropSlotKey = '';
  const slot = $('#dropSlot');
  if (slot) slot.remove();
}

// 透镜栏是投放区（v6）：
//   · 拖到**某一行过滤器上** = 把这一项加进那个过滤器
//   · 拖到栏里的空处       = 用这一项新建一个过滤器
// 标签和普通项都收——语义差别在读的时候（标签 = 含它标记的一切）。
function wireLensDrop() {
  const sec = $('#secLens');
  if (!sec) return;
  sec.addEventListener('dragover', ev => {
    if (!dragItem || ev.target.closest('.lentry')) return;   // 行上的事交给行自己
    const n = state.itemById[dragItem];
    if (!n) return;
    ev.preventDefault();
    ev.dataTransfer.dropEffect = 'copy';
    hideDropSlot();
    sec.classList.add('dropinto');
    dragTip('用「' + n.label + '」新建一个过滤器');
  });
  sec.addEventListener('dragleave', ev => {
    if (ev.target === sec || !sec.contains(ev.relatedTarget)) sec.classList.remove('dropinto');
  });
  sec.addEventListener('drop', async ev => {
    if (!dragItem || ev.target.closest('.lentry')) return;
    ev.preventDefault();
    ev.stopPropagation();
    const n = state.itemById[dragItem];
    clearDropMarks();
    if (!n) return;
    await newLens([n.id]);
  });
}

// 拖到某一行过滤器上 = 加进那个过滤器
function wireLensRowDrop(row, f) {
  row.addEventListener('dragover', ev => {
    if (!dragItem) return;
    const n = state.itemById[dragItem];
    if (!n) return;
    ev.preventDefault();
    ev.stopPropagation();
    const has = (f.members || []).includes(n.id);
    ev.dataTransfer.dropEffect = has ? 'none' : 'copy';
    clearDropMarks();
    row.classList.toggle('dropinto', !has);
    dragTip(has ? '已经在「' + f.name + '」里了' : '加进「' + f.name + '」');
  });
  row.addEventListener('drop', async ev => {
    if (!dragItem) return;
    ev.preventDefault();
    ev.stopPropagation();
    const n = state.itemById[dragItem];
    clearDropMarks();
    if (!n || (f.members || []).includes(n.id)) return;
    try {
      await call('lens.additem', { id: f.id, items: [n.id] });
      toast('「' + n.label + '」已加进「' + f.name + '」');
      await refresh();
    } catch (e) { /* call() 已 toast */ }
  });
}

// 过滤器行之间互拖 = 调顺序
function wireLensReorder(row, f) {
  row.draggable = true;
  row.addEventListener('dragstart', ev => {
    ev.stopPropagation();
    dragLens = f.id;
    ev.dataTransfer.effectAllowed = 'move';
    ev.dataTransfer.setData('text/plain', f.id);
    document.body.classList.add('dragging');
    dragTip('拖到别的过滤器上调顺序');
  });
  row.addEventListener('dragend', () => {
    dragLens = null;
    document.body.classList.remove('dragging');
    clearDropMarks();
    dragTip(null);
  });
  row.addEventListener('dragover', ev => {
    if (!dragLens || dragLens === f.id) return;
    ev.preventDefault();
    ev.stopPropagation();
    ev.dataTransfer.dropEffect = 'move';
    clearDropMarks();
    row.classList.add('dropinto');
  });
  row.addEventListener('drop', async ev => {
    if (!dragLens || dragLens === f.id) return;
    ev.preventDefault();
    ev.stopPropagation();
    const moving = dragLens;
    clearDropMarks();
    try {
      await call('lens.move', { id: moving, before: f.id });
      await refresh();
    } catch (e) { /* call() 已 toast */ }
  });
}

function clearDropMarks() {
  hideDropSlot();
  $('#secLens')?.classList.remove('dropinto');
  document.querySelectorAll('.dropinto, .dropbad, .dropgroup')
      .forEach(el => el.classList.remove('dropinto', 'dropbad', 'dropgroup'));
}

// 把 moving 插到 anchor 的前面/后面：只改 moving 的 ord（取邻居的中值），
// 中值挤没了才把这一组重排一遍。
async function reorderInto(moving, anchorId, after) {
  const box = $('#poolList');
  const rows = [...box.querySelectorAll('.prow')].map(el => el.dataset.id);
  const seq = rows.map(id => state.itemById[id]).filter(Boolean);
  const ai = seq.findIndex(n => n.id === anchorId);
  if (ai < 0) return;
  const before = after ? seq[ai] : seq[ai - 1];
  const behind = after ? seq[ai + 1] : seq[ai];
  const lo = before ? ordOf(before) : NaN;
  const hi = behind ? ordOf(behind) : NaN;
  let want;
  if (Number.isFinite(lo) && Number.isFinite(hi)) want = (lo + hi) / 2;
  else if (Number.isFinite(lo)) want = lo + ORD_GAP;
  else if (Number.isFinite(hi)) want = hi - ORD_GAP;
  else want = NaN;

  try {
    if (!Number.isFinite(want) || (Number.isFinite(lo) && Number.isFinite(hi) &&
        Math.abs(hi - lo) < 1e-6)) {
      // 这一组还没有 ord，或者中间挤不下了：整组重排一遍（间隔 1024）
      const order = seq.filter(n => n.id !== moving);
      const at = after ? order.findIndex(n => n.id === anchorId) + 1
                       : order.findIndex(n => n.id === anchorId);
      order.splice(Math.max(0, at), 0, state.itemById[moving]);
      for (let i = 0; i < order.length; i++)
        await call('item.setmeta', { id: order[i].id, meta: { ord: String((i + 1) * ORD_GAP) } });
    } else {
      await call('item.setmeta', { id: moving, meta: { ord: String(want) } });
    }
    await refresh();
  } catch (e) { /* call() 已 toast */ }
}

function reflectFocus() {
  document.querySelectorAll('#poolList .prow').forEach(el =>
    el.classList.toggle('focus', el.dataset.id === ui.focus));
}

async function openItem(n) {
  if (!n.ref) {
    toast('这个条目没有路径 / 链接可打开');
    return;
  }
  await call('item.open', { id: n.id });
}

function toggleTagFilter(label) {
  const i = ui.ftags.indexOf(label);
  if (i >= 0) ui.ftags.splice(i, 1);
  else ui.ftags.push(label);
  applyTagFilter().then(() => {
    renderPool();
    renderInspector();
  });
}

// -------- context menus

// 「新条目」的菜单片段（item 2：侧栏那个按钮退役了，入口全在右键里）。
// intoTag 给了就建完自动挂上去。
function newItemEntries(intoTag) {
  const suffix = intoTag ? '（挂到「' + (state.itemById[intoTag] || {}).label + '」下）' : '';
  return [
    { label: '＋ 新条目…' + suffix, fn: () => openAdd(null, intoTag) },
    { label: '文字 / 链接 / 文件 / 图片 ›', sub: [
        { label: '文字', fn: () => openAdd('text', intoTag) },
        { label: '链接', fn: () => openAdd('url', intoTag) },
        { label: '文件', fn: () => openAdd('file', intoTag) },
        { label: '图片', fn: () => openAdd('image', intoTag) },
        { label: '标签', fn: () => openAdd('tag', intoTag) },
      ] },
  ];
}

// 视图空白处的右键菜单（平铺 / 标签 / 链路图共用这一套开头）
function blankMenuEntries() {
  return [
    ...newItemEntries(''),
    '-',
    { label: '＋ 新建过滤器…', fn: () => newLens() },
  ];
}

function itemMenu(n) {
  if (n.kind === 'tag') return tagMenuEntries(n);
  const entries = [];
  // v2.17：右侧那条导航栏删了，它上面的动作挪到这儿（预览是系统窗口，
  // 预览区域内的右键收不到，所以入口只能在侧栏这一行上）
  if (larkDocRef(n)) {
    entries.push({
      label: ui.docMode === 'web' ? '读正文（飞书 API 取，不用授权）' : '看网页版',
      fn: () => setDocMode(ui.docMode === 'web' ? 'read' : 'web'),
    });
  }
  if (webPreviewable(n) && ui.focus === n.id)
    entries.push({ label: '刷新预览', fn: () => reloadPreview() });
  if (ui.focus === n.id)
    entries.push({ label: '关掉预览（丢掉页面）', fn: () => {
        if (shellHost()) shellHost().postMessage({ op: 'preview.drop' });
        closeInspector();
      } });
  if (entries.length) entries.push('-');
  if (n.ref) {
    entries.push({ label: '打开（系统默认方式）', fn: () => openItem(n) });
    entries.push({
      label: n.kind === 'file' ? '复制路径' : '复制链接', fn: async () => {
        try {
          await navigator.clipboard.writeText(n.ref);
          toast('已复制');
        } catch (e) {
          toast('复制失败', true);
        }
      },
    });
    entries.push('-');
  }
  entries.push({ label: '标签', sub: tagSubFor(n.id) });
  entries.push({ label: '加进过滤器 ›', sub: () => lensAddSub(n.id) });
  entries.push({ label: '编辑…', fn: () => openEdit(n) });
  entries.push('-');
  entries.push({
    label: '删除', danger: true, fn: async () => {
      const yes = await askYes(`把「${n.label}」从池子里删除？`,
        '它在所有透镜里的标签关系会一起删除，不可恢复。');
      if (!yes) return;
      await call('item.delete', { ids: [n.id] });
      if (ui.focus === n.id) ui.focus = null;
      await refresh();
    },
  });
  return entries;
}

// 标签子菜单（item 7）：**照「标签」视图的层级来** —— 先列根标签，悬停一个
// 父标签就往里展开它的子标签，可以一直往下。点标签本身 = 打上 / 取下（不关菜单，
// 原地刷新勾）。
//
// 为什么不平铺：标签一多，平铺的字母序里根本找不到"某个大类下面的那个小标签"，
// 而用户脑子里的结构就是「标签」视图那棵树。
//
// v6 的规则在这里也要说清楚：打上更具体的标签会**顺手取代**已有的上级标签；
// 反过来（已经挂了子标签，再想挂父标签）后端会拒，toast 里有人话。
function tagKidsMap() {
  const byId = {};
  state.items.forEach(t => { if (t.kind === 'tag') byId[t.id] = t; });
  const kids = {}, hasParent = new Set();
  state.edges.forEach(e => {
    if (!byId[e.child] || !byId[e.parent]) return;
    (kids[e.parent] = kids[e.parent] || []).push(e.child);
    hasParent.add(e.child);
  });
  const roots = Object.values(byId).filter(t => !hasParent.has(t.id))
      .sort((a, b) => a.label.localeCompare(b.label));
  return { byId, kids, roots };
}

// 给一个条目 id 生成层级标签菜单。toggle(tagItem) 负责真正的打上/取下。
function tagTreeEntries(selfId, checkedOf, toggle, newLabel, onNew) {
  const build = (list, depth, seen) => list.map(t => {
    const kids = (tagKidsMap().kids[t.id] || [])
        .map(k => state.itemById[k]).filter(Boolean)
        .filter(k => k.id !== selfId && !seen.has(k.id))
        .sort((a, b) => a.label.localeCompare(b.label));
    const e = {
      label: t.label,
      hue: hueOf(t.label),
      checked: checkedOf(t.id),
      keep: true,
      fn: () => toggle(t),
    };
    if (kids.length && depth < 6) {
      const next = new Set([...seen, t.id]);
      e.sub = () => build(kids, depth + 1, next);
    }
    return e;
  });
  return () => {
    const { roots } = tagKidsMap();
    const es = build(roots.filter(t => t.id !== selfId), 0, new Set([selfId]));
    if (es.length) es.push('-');
    es.push({ label: newLabel, fn: onNew });
    return es;
  };
}

// 打标签的公共出口：把"取代了谁"这件事说出来
async function applyTag(ids, label) {
  const r = await call('tag.apply', { items: ids, label });
  if (r.errors && r.errors.length) {
    toast(r.errors.join('；'), true);
    return r;
  }
  const rep = (r.replaced || []).filter((v, i, a) => a.indexOf(v) === i);
  if (rep.length) toast('已用「' + label + '」取代更笼统的「' + rep.join('、') + '」');
  return r;
}

function tagSubFor(id) {
  const cur = () => new Set((state.itemById[id] || {}).tags || []);
  return tagTreeEntries(
      id,
      tid => cur().has(tid),
      async t => {
        if (cur().has(t.id)) await call('edge.del', { child: id, parent: t.id });
        else await applyTag([id], t.label);
        await refresh();
      },
      '＋ 新建标签并打上',
      async () => {
        const v = await askText('新建标签并打上', { placeholder: '标签名（如 状态:进行中）' });
        if (v == null || !v.trim()) return;
        await applyTag([id], v.trim());
        await refresh();
      });
}

// 标签自己的「上级标签」用同一套层级逻辑（成环 / 冗余都由后端拦，toast 报人话）
function parentSubFor(t) {
  const cur = () => new Set(state.edges.filter(e => e.child === t.id).map(e => e.parent));
  return tagTreeEntries(
      t.id,
      pid => cur().has(pid),
      async p => {
        if (cur().has(p.id)) await call('edge.del', { child: t.id, parent: p.id });
        else await applyTag([t.id], p.label);
        await refresh();
      },
      '＋ 新建上级标签',
      async () => {
        const v = await askText('给「' + t.label + '」新建上级标签', { placeholder: '上级标签名' });
        if (v == null || !v.trim()) return;
        await applyTag([t.id], v.trim());
        await refresh();
      });
}

function tagMenuEntries(t) {
  return [
    ...newItemEntries(t.id),
    '-',
    { label: '加进过滤器 ›', sub: () => lensAddSub(t.id) },
    { label: '在链路图里定位', fn: () => gotoGraph(t.id) },
    { label: '按它筛选', fn: () => toggleTagFilter(t.label) },
    '-',
    {
      label: '改名', fn: async () => {
        const v = await askText('标签改名', { value: t.label });
        if (v == null || !v.trim()) return;
        await call('item.rename', { id: t.id, label: v.trim() });
        await refresh();
      },
    },
    { label: '上级标签', sub: parentSubFor(t) },
    '-',
    {
      label: '删除标签', danger: true, fn: async () => {
        const yes = await askYes(`删除标签「${t.label}」？`,
          '所有透镜里挂着它的关系会一起删除，不可恢复。');
        if (!yes) return;
        await call('item.delete', { ids: [t.id] });
        if (ui.focus === t.id) ui.focus = null;
        if (ui.gfocus === t.id) ui.gfocus = null;
        await refresh();
      },
    },
  ];
}

function tagMenu(t, x, y) {
  openMenu(x, y, tagMenuEntries(t));
}

// 「加进过滤器 ›」：列出所有过滤器，勾 = 这一项已经在里头（点一下切换）
function lensAddSub(id) {
  const fs = state.lenses || [];
  const es = fs.map(f => ({
    label: f.name,
    checked: (f.members || []).includes(id),
    keep: true,
    fn: async () => {
      const has = (f.members || []).includes(id);
      await call(has ? 'lens.delitem' : 'lens.additem', { id: f.id, items: [id] });
      await refresh();
    },
  }));
  if (es.length) es.push('-');
  es.push({ label: '＋ 用它新建一个过滤器…', fn: () => newLens([id]) });
  return es;
}

async function tagPrompt(ids) {
  const v = await askText(ids.length > 1 ? `给 ${ids.length} 个条目打标签` : '打标签', {
    placeholder: '标签名（不存在会自动创建）',
  });
  if (v == null || !v.trim()) return;
  const r = await applyTag(ids, v.trim());
  if (!(r.errors || []).length && !(r.replaced || []).length) toast('已打上「' + v.trim() + '」');
  await refresh();
}

// 选中一个条目并在主区域展开它。「链路图」页签下不重建侧栏——重建会把
// 图的 SVG 和正在跑的聚焦动画一起掀掉——只把选中环挪到对应节点上。
function focusItem(id) {
  navPush(id);
  ui.focus = id;
  if (ui.view === 'dag') {
    reflectGraphSel();
    renderInspector();
    return;
  }
  renderPool();
  reflectFocus();
  renderInspector();
  const row = document.querySelector(`.prow[data-id="${CSS.escape(id)}"]`);
  if (row) row.scrollIntoView({ block: 'nearest' });
}

// 从别处（标签右键菜单）跳进链路图并聚焦某个节点
function gotoGraph(id) {
  ui.view = 'dag';
  localStorage.setItem('tl.view', 'dag');
  ui.gfocus = id;
  ui.vb = null;
  renderPool();          // 建图；renderGraph 收尾会套用 ui.gfocus
  if (GG) {
    GG.cam = true;
    gHeat(.9);
  }
  renderInspector();
}

function renderDatalist() {
  const dl = $('#labelList');
  dl.innerHTML = '';
  const seen = new Set();
  state.items.forEach(n => {
    if (n.kind !== 'tag' || seen.has(n.label)) return;
    seen.add(n.label);
    const o = document.createElement('option');
    o.value = n.label;
    dl.appendChild(o);
  });
}

// ================================================================ inspector

const META_LABELS = {
  due: '截止', start: '开始', end: '结束', organizer: '组织者',
  group: '分组', kv: '摘要', desc: '简介', sender: '发送人',
  chat: '会话', time: '时间', date: '日期',
};

function showView(id) {
  ['viewImage', 'viewWeb', 'viewText', 'viewInfo', 'viewLark', 'viewIdle', 'viewDoc']
      .forEach(v => {
        const el = $('#' + v);
        const show = v === id;
        if (!el.hidden && show) return;   // 已显示就别重播入场动画
        el.hidden = !show;
        if (show && !RM) {                // 视图切换 tween：淡入 + 轻微上移
          el.classList.remove('vin');
          void el.offsetWidth;
          el.classList.add('vin');
        }
      });
  if (id !== 'viewLark') stopLarkPoll();   // 离开小飞书就停轮询
}

// 平铺/标签页签下无选中时的空态（链路图挪进侧栏页签后，主区域不再默认画图）
// 取消选中（原来是那条栏上的 ✕，现在走右键 / Esc）
function closeInspector() {
  ui.focus = null;
  reflectFocus();
  reflectGraphSel();
  renderInspector();
}

function renderIdle() {
  const f = activeLens();
  $('#idleName').textContent = f ? f.name : '全部';
}

// 能进网页预览的条目：链接一律可以；审批的 ref 是 feishuapp 普通页面
// （预览 profile 里 SSO/OAuth 已通，直接就地办审批），也走预览。
// 其余 lark 条目 ref 是 applink（客户端专属），维持信息卡。
function webPreviewable(n) {
  if (!n || !n.ref || !/^https?:\/\//i.test(n.ref)) return false;
  return n.kind === 'url' || n.kind === 'lark-approval';
}

function renderInspector() {
  const n = ui.focus && state.itemById[ui.focus];
  // 飞书文档默认走「读正文」：正文自己取自己渲染，不去撞预览里的设备可信墙
  const asDoc = !!larkDocRef(n) && ui.docMode !== 'web';
  // 壳内：不是网页预览条目就把原生预览收起来（否则它会盖住图/大图/信息卡）
  if (!webPreviewable(n) || asDoc) shellSync(null);

  if (!n) {
    const f = $('#insFrame');
    if (f.src) {
      f.removeAttribute('src');
      f.dataset.for = '';
    }
    // 无选中时的底视图：小飞书（ui.mode）＞空态。链路图在侧栏页签里，不再占主区域。
    if (ui.mode === 'lark') {
      showView('viewLark');
      renderLark();
    } else {
      showView('viewIdle');
      renderIdle();
    }
    return;
  }

  if (!webPreviewable(n)) {
    const f = $('#insFrame');
    if (f.src) {
      f.removeAttribute('src');
      f.dataset.for = '';
    }
  }

  switch (n.kind) {
    case 'tag':
      showView('viewInfo');
      renderInfoCard(n);
      break;
    case 'lark-chat':
    case 'lark-msg':
      showLarkItem(n);   // 直接定位到那条会话 / 那条消息，不给模板信息卡
      break;
    case 'image':
      showView('viewImage');
      $('#insImg').src = n.ref ? '/' + n.ref.replace(/^\//, '') : '';
      break;
    case 'text':
      showView('viewText');
      $('#insText').textContent = n.note || n.label;
      break;
    default:
      if (asDoc) {
        showDoc(n);   // 飞书文档：正文走 API 自己渲染
      } else if (webPreviewable(n)) {
        showWeb(n);   // 链接 + 审批（feishuapp 页面，预览里带 SSO 直接办）
      } else {
        showView('viewInfo');
        renderInfoCard(n);
      }
  }
}

// ---------- 链接预览（双宿主）----------
// iframe 内嵌有三层墙：X-Frame-Options/CSP、SameSite=Lax cookie 不进跨站子框架、
// frame-buster JS。三层都只管子框架——所以用**顶层浏览上下文**：
//  · 原生壳（taglens_shell.exe）里：window.chrome.webview 存在 → 选中链接
//    条目时把壳的预览视图**直接盖在内容区**（shellSync 把 #pvHost 的矩形
//    量给宿主）。不探测、不弹卡片，就是"在中间打开"。
//  · 普通浏览器里：能嵌走 iframe；被拒的走 window.open(url,'tlpreview')
//    命名复用分屏窗（对已有窗口是「导航」而非「新开」，不吃弹窗拦截、
//    不抢焦点；登录态与浏览器一致）。
// 壳的预览 profile（.webview2/）与日常 Edge 隔离，首次要在预览里登录一次。

const preview = { win: null, pane: false, url: '' };

// 懒取（而不是 boot 时定死），方便在普通浏览器里 stub 测试
function shellHost() {
  return (window.chrome && window.chrome.webview) || null;
}

function previewAlive() {
  return !!(preview.win && !preview.win.closed);
}

// #pvHost 的矩形（物理像素、相对窗口客户区——壳按这个摆预览视图）
function pvRectPx() {
  const r = $('#pvHost').getBoundingClientRect();
  const s = window.devicePixelRatio || 1;
  return {
    x: Math.round(r.left * s), y: Math.round(r.top * s),
    w: Math.round(r.width * s), h: Math.round(r.height * s),
  };
}

// 壳内预览与选中项对齐：url=null 收起；同 url 只刷新矩形（不重载页面）
function shellSync(url) {
  const host = shellHost();
  if (!host) return;
  if (!url) {
    if (preview.pane) {
      host.postMessage({ op: 'preview.close' });
      preview.pane = false;
      preview.url = '';
      veiled = false;   // 收起即复位掀帘状态（壳侧 close 本来就重置）
    }
    return;
  }
  const rect = pvRectPx();
  if (!preview.pane || preview.url !== url) {
    host.postMessage({ op: 'preview', url, rect });
    preview.pane = true;
    preview.url = url;
    veiled = false;
  } else {
    host.postMessage({ op: 'preview.rect', rect });
  }
}

// 飞书 applink 永远走「打开」拉客户端，不进分屏窗
function isApplink(u) {
  try {
    return /(^|\.)applink\.(feishu\.cn|larksuite\.com)$/i.test(new URL(u).host);
  } catch (e) {
    return false;
  }
}

// 首开位置：贴主窗右缘；屏幕右侧放不下就叠在右半屏（features 只在创建时生效）
function previewFeatures() {
  const gap = 8;
  const sl = screen.availLeft || 0, st = screen.availTop || 0;
  const sw = screen.availWidth || 1280, sh = screen.availHeight || 800;
  let L = Math.round(window.screenX + window.outerWidth) + gap;
  let T = Math.max(st, Math.round(window.screenY));
  let W = sl + sw - L - gap;
  if (W < 420) {
    W = Math.max(560, Math.round(sw * 0.45));
    L = sl + sw - W;
  }
  W = Math.min(W, 1200);
  let H = Math.max(480, Math.round(window.outerHeight));
  if (T + H > st + sh) H = st + sh - T;
  return `popup=yes,left=${L},top=${T},width=${W},height=${H}`;
}

function openPreview(url) {
  const w = window.open(url, 'tlpreview', previewFeatures());
  if (!w) {
    toast('弹窗被浏览器拦截了：允许本站弹窗后再点一次', true);
    return false;
  }
  preview.win = w;
  preview.url = url;
  return true;
}

function navPreview(url) {
  if (!previewAlive()) return openPreview(url);
  if (preview.url !== url) {
    const w = window.open(url, 'tlpreview');   // 复用命名窗口：原窗导航，不新开不抢焦点
    if (w) preview.win = w;
    preview.url = url;
  }
  return true;
}

// 关旧开新 = 把弹窗重新贴回主窗右缘（浏览器模式专用）
function redockPreview(url) {
  const target = url || preview.url;
  try {
    if (previewAlive()) preview.win.close();
  } catch (e) { /* 跨域窗口 close 也允许，稳妥兜一层 */ }
  preview.win = null;
  if (target) openPreview(target);
}

// 原因卡三态（浏览器模式；壳内只用 applink 态——其余链接直接原生预览，无卡片）
function webCard(mode, n, p) {
  $('#webBlocked').hidden = false;
  $('#webBlockTitle').textContent =
    mode === 'popup' ? '已在分屏预览窗打开' :
    mode === 'applink' ? '这是飞书应用链接' : '这个站点不允许被内嵌';
  $('#webBlockReason').textContent =
    mode === 'popup' ? urlBrief(n.ref) :
    mode === 'applink' ? '会拉起飞书客户端，直接「打开」最顺。' :
    (p.reason || '站点拒绝被内嵌') + (p.status ? `（HTTP ${p.status}）` : '');
  $('#webSplit').hidden = mode !== 'closed';
  $('#webFocus').hidden = mode !== 'popup';
  $('#webRedock').hidden = mode !== 'popup';
  $('#webSplitHint').hidden = mode !== 'closed';
  $('#webOpen').classList.toggle('primary', mode === 'applink');
}

// 链接预览。壳内：一律原生视图直接盖在内容区（不探测、不弹卡片，applink 例外）。
// 浏览器：先探测能否内嵌；能嵌走 iframe，被拒走分屏预览窗三态卡。
async function showWeb(n) {
  showView('viewWeb');
  hidePvNotice();      // 换条目了，上一条的授权提示不该跟着走
  const f = $('#insFrame');
  const blocked = $('#webBlocked');
  const ph = $('#pvHost');

  if (shellHost()) {
    f.hidden = true;
    f.removeAttribute('src');
    f.dataset.for = '';
    if (isApplink(n.ref)) {
      ph.hidden = true;
      shellSync(null);
      webCard('applink', n, {});
      return;
    }
    blocked.hidden = true;
    ph.hidden = false;
    shellSync(n.ref);   // 量 #pvHost 矩形发给壳，预览就地盖上
    return;
  }

  let p = probeCache[n.id];
  if (!p) {
    blocked.hidden = true;
    f.hidden = true;
    try {
      p = await call('url.probe', { url: n.ref });
    } catch (e) {
      p = { embeddable: false, reason: '探测失败' };
    }
    probeCache[n.id] = p;
    if (ui.focus !== n.id) return;  // user moved on meanwhile
  }
  if (p.embeddable) {
    blocked.hidden = true;
    f.hidden = false;
    if (f.dataset.for !== n.id) {
      f.dataset.for = n.id;
      f.src = n.ref;  // 同一浏览器会话，站点 cookie 自动带上
    }
    return;
  }
  f.hidden = true;
  f.removeAttribute('src');
  f.dataset.for = '';
  if (isApplink(n.ref)) {
    webCard('applink', n, p);
  } else if (previewAlive()) {
    navPreview(n.ref);              // 分屏模式：选中即切换
    webCard('popup', n, p);
  } else {
    webCard('closed', n, p);
  }
}

function renderInfoCard(n) {
  const box = $('#insInfo');
  box.innerHTML = '';
  const meta = n.meta || {};

  const grid = div('info-grid');
  const addRow = (k, v, mono) => {
    if (!v) return;
    grid.appendChild(div('ik', k));
    grid.appendChild(div('iv' + (mono ? ' mono' : ''), v));
  };
  addRow('类型', kindOf(n.kind).t);
  for (const k of ['date', 'start', 'end', 'due', 'organizer', 'group', 'kv', 'sender', 'chat', 'time', 'desc'])
    if (meta[k]) addRow(META_LABELS[k] || k, meta[k]);
  addRow(n.kind === 'file' ? '路径' : '链接', n.ref, true);
  box.appendChild(grid);

  if (meta.excerpt) box.appendChild(div('info-quote', meta.excerpt));
  else if (n.note) box.appendChild(div('info-quote', n.note));

  if (n.tags.length) {
    const tr = div('info-tags');
    n.tags.forEach(tid => tr.appendChild(tagChip(labelOf(tid), {
      onClick: () => toggleTagFilter(labelOf(tid)),
      onRemove: async () => {
        await call('edge.del', { child: n.id, parent: tid });
        await refresh();
      },
      removeTitle: '摘掉',
    })));
    box.appendChild(tr);
  }

  const acts = div('row');
  if (n.ref) acts.appendChild(btn('mini primary', '打开', () => openItem(n)));
  acts.appendChild(btn('mini', '打标签…', () => tagPrompt([n.id])));
  acts.appendChild(btn('mini', '编辑…', () => openEdit(n)));
  box.appendChild(acts);
}

// ================================================================ edit dialog

function openEdit(n) {
  editState = n;
  const isText = n.kind === 'text';
  const isTag = n.kind === 'tag';
  $('#editLabelLabel').textContent = isTag ? '标签名' : '名称';
  $('#editLabel').hidden = isText;
  $('#editLabelLabel').hidden = isText;
  $('#editLabel').value = n.label;
  $('#editRefWrap').hidden = isText || isTag;
  $('#editRef').value = n.ref || '';
  $('#editKindWrap').hidden = isTag;
  const sel = $('#editKind');
  sel.innerHTML = '';
  for (const k in KINDS) {
    if (k === 'tag') continue;
    const o = document.createElement('option');
    o.value = k;
    o.textContent = KINDS[k].t;
    if ((n.kind || 'text') === k) o.selected = true;
    sel.appendChild(o);
  }
  $('#editNoteLabel').textContent = isText ? '内容' : '备注';
  $('#editNote').value = n.note || (isText ? n.label : '');
  $('#edit').hidden = false;
  setTimeout(() => (isText ? $('#editNote') : $('#editLabel')).focus(), 0);
}

async function saveEdit() {
  const n = editState;
  if (!n) return;
  const isText = n.kind === 'text';
  const isTag = n.kind === 'tag';
  try {
    if (isTag) {
      const v = $('#editLabel').value.trim();
      if (v && v !== n.label) await call('item.rename', { id: n.id, label: v });
      await call('item.update', { id: n.id, ref: n.ref, kind: 'tag', note: $('#editNote').value });
    } else if (isText && $('#editKind').value === 'text') {
      const full = $('#editNote').value;
      if (!full.trim()) {
        toast('内容不能为空', true);
        return;
      }
      const first = full.split('\n')[0];
      const label = first.length > 60 ? first.slice(0, 60) + '…' : (first || '(文字)');
      await call('item.update', { id: n.id, ref: n.ref, kind: 'text', note: full });
      await call('item.rename', { id: n.id, label });
    } else {
      // 普通条目，或文字条目改成了别的类型：名称/路径/类型/备注全部照填
      const v = ($('#editLabel').hidden ? n.label : $('#editLabel').value.trim()) || n.label;
      if (v !== n.label) await call('item.rename', { id: n.id, label: v });
      delete probeCache[n.id];
      await call('item.update', {
        id: n.id,
        ref: $('#editRefWrap').hidden ? n.ref : $('#editRef').value.trim(),
        kind: $('#editKind').value, note: $('#editNote').value,
      });
    }
    $('#edit').hidden = true;
    editState = null;
    await refresh();
    toast('已保存');
  } catch (e) { /* toast shown by call() */ }
}

// ================================================================ add dialog

const add = { tab: 'text' };

// intoTag：建完自动挂到这个标签底下（从标签的右键菜单进来时用）
function openAdd(tab, intoTag) {
  add.intoTag = intoTag || '';
  add.tab = tab || add.tab || 'text';
  pendingImg = null;
  $('#addImgPreview').hidden = true;
  $('#addImgHint').hidden = false;
  ['addTextBody', 'addUrlRef', 'addUrlLabel', 'addFileRef', 'addFileLabel',
   'addImgLabel', 'addTagLabel', 'addTagParent'].forEach(id => ($('#' + id).value = ''));
  $('#add').hidden = false;
  switchAddTab(add.tab);
}

function switchAddTab(tab) {
  add.tab = tab;
  document.querySelectorAll('#addTabs button').forEach(b =>
    b.classList.toggle('on', b.dataset.tab === tab));
  document.querySelectorAll('#add .add-pane').forEach(p =>
    (p.hidden = p.dataset.pane !== tab));
  const focus = { text: 'addTextBody', url: 'addUrlRef', file: 'addFileRef',
                  image: 'addImgZone', tag: 'addTagLabel' }[tab];
  setTimeout(() => $('#' + focus)?.focus(), 0);
}

async function submitAdd() {
  try {
    let made = null;
    if (add.tab === 'text') {
      const full = $('#addTextBody').value;
      if (!full.trim()) {
        toast('写点内容', true);
        return;
      }
      const first = full.split('\n')[0];
      const label = first.length > 60 ? first.slice(0, 60) + '…' : (first || '(文字)');
      made = await call('item.add', { label, ref: '', kind: 'text', note: full });
    } else if (add.tab === 'url') {
      const ref = $('#addUrlRef').value.trim();
      if (!/^https?:\/\//i.test(ref)) {
        toast('链接要以 http(s):// 开头', true);
        return;
      }
      const label = $('#addUrlLabel').value.trim() || ref;
      made = await call('item.add', { label, ref, kind: 'url' });
    } else if (add.tab === 'file') {
      const ref = $('#addFileRef').value.trim();
      if (!ref) {
        toast('填一个文件路径', true);
        return;
      }
      const label = $('#addFileLabel').value.trim() || baseName(ref);
      made = await call('item.add', { label, ref, kind: 'file' });
    } else if (add.tab === 'image') {
      if (!pendingImg) {
        toast('先粘贴或选择一张图片', true);
        return;
      }
      const up = await uploadImage(pendingImg);
      if (!up) return;
      const d = new Date();
      const label = $('#addImgLabel').value.trim() ||
        `截图 ${d.getMonth() + 1}-${String(d.getDate()).padStart(2, '0')} ` +
        `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
      made = await call('item.add', { label, ref: up.path, kind: 'image' });
    } else if (add.tab === 'tag') {
      const label = $('#addTagLabel').value.trim();
      if (!label) {
        toast('填一个标签名', true);
        return;
      }
      const r = await call('tag.apply', { items: [], label });
      const parent = $('#addTagParent').value.trim();
      if (parent && parent !== label) {
        const pr = await call('tag.apply', { items: [r.id], label: parent });
        if (pr.errors && pr.errors.length) toast(pr.errors.join('；'), true);
      }
      made = r;
    }
    $('#add').hidden = true;
    // 从标签的右键菜单进来的：建完直接挂到那个标签下（这是"在这里新建"的意思）
    let into = '';
    if (made && made.id && add.intoTag) {
      const t = state.itemById[add.intoTag];
      if (t && t.id !== made.id) {
        try {
          await applyTag([made.id], t.label);
          into = t.label;
        } catch (e) { /* call() 已 toast */ }
      }
    }
    add.intoTag = '';
    await refresh();
    if (made && made.id) focusItem(made.id);
    toast(into ? '已加入池子并挂到「' + into + '」下' : '已加入池子');
  } catch (e) { /* toast shown by call() */ }
}

async function uploadImage(file) {
  const buf = await file.arrayBuffer();
  let up;
  try {
    const resp = await fetch('/api/asset', {
      method: 'POST',
      headers: { 'Content-Type': file.type || 'image/png' },
      body: buf,
    });
    up = await resp.json();
  } catch (e) {
    showConn();
    return null;
  }
  if (!up.ok) {
    toast(up.error || '图片保存失败', true);
    return null;
  }
  return up;
}

function setPendingImg(file) {
  pendingImg = file;
  const img = $('#addImgPreview');
  img.src = URL.createObjectURL(file);
  img.hidden = false;
  $('#addImgHint').hidden = true;
}

async function pasteImageDirect(file) {
  const up = await uploadImage(file);
  if (!up) return;
  const d = new Date();
  const label = `截图 ${d.getMonth() + 1}-${String(d.getDate()).padStart(2, '0')} ` +
    `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
  const r = await call('item.add', { label, ref: up.path, kind: 'image' });
  await refresh();
  focusItem(r.id);
  toast('截图已入池');
}

// ================================================================ import

const imp = { tab: 'todo', cands: [], checked: new Set(), fetched: false };

function openImport() {
  $('#imp').hidden = false;
  switchImpTab(imp.tab, true);
}

function switchImpTab(tab, keep) {
  imp.tab = tab;
  if (!keep) {
    imp.cands = [];
    imp.checked = new Set();
    imp.fetched = false;
  }
  document.querySelectorAll('#impTabs button').forEach(b =>
    b.classList.toggle('on', b.dataset.tab === tab));
  $('#impDays').hidden = tab !== 'events';
  $('#impQuery').hidden = tab !== 'chats' && tab !== 'msgs';
  $('#impQuery').placeholder = tab === 'msgs' ? '搜消息关键词（必填）…' : '搜会话名（留空 = 我的最近会话）…';
  $('#impStatus').textContent = imp.fetched ? '' : '点「拉取」从飞书取列表';
  renderImpList();
}

async function impFetch() {
  const b = $('#btnImpFetch');
  b.disabled = true;
  $('#impStatus').textContent = '拉取中…（走本机 lark-cli，首次可能要几秒）';
  try {
    const r = await call('lark.fetch', {
      what: imp.tab,
      query: $('#impQuery').value.trim(),
      days: parseInt($('#impDays').value, 10) || 7,
    });
    imp.cands = r.candidates || [];
    imp.fetched = true;
    imp.checked = new Set();
    const have = new Set(state.items.map(n => n.ext).filter(Boolean));
    imp.cands.forEach((c, i) => {
      if (!have.has(c.ext)) imp.checked.add(i);
    });
    $('#impStatus').textContent = r.error
      ? `部分来源失败：${r.error}`
      : imp.cands.length ? '' : '什么都没拉到';
  } catch (e) {
    $('#impStatus').textContent = '';
  } finally {
    b.disabled = false;
    renderImpList();
  }
}

function candInfo(c) {
  const m = c.meta || {};
  switch (c.kind) {
    case 'lark-task': return m.due ? '截止 ' + m.due : '';
    case 'lark-approval': return [m.group, m.kv].filter(Boolean).join(' · ');
    case 'lark-event': return [m.start && `${m.start} ~ ${m.end || ''}`, m.organizer].filter(Boolean).join(' · ');
    case 'lark-chat': return m.desc || '';
    case 'lark-msg': return [m.chat, m.time].filter(Boolean).join(' · ');
    default: return c.note || '';
  }
}

function renderImpList() {
  const box = $('#impList');
  box.innerHTML = '';
  const have = new Set(state.items.map(n => n.ext).filter(Boolean));
  imp.cands.forEach((c, i) => {
    const row = div('crow');
    const chk = document.createElement('input');
    chk.type = 'checkbox';
    chk.checked = imp.checked.has(i);
    const toggle = () => {
      imp.checked.has(i) ? imp.checked.delete(i) : imp.checked.add(i);
      renderImpList();
    };
    chk.addEventListener('click', ev => {
      ev.stopPropagation();
      toggle();
    });
    row.addEventListener('click', toggle);
    row.appendChild(chk);
    const body = div('cbody');
    const l1 = div('clabel');
    l1.appendChild(kindBadge(c.kind));
    l1.appendChild(document.createTextNode(' ' + c.label));
    body.appendChild(l1);
    const info = candInfo(c);
    if (info) body.appendChild(div('cnote', info));
    row.appendChild(body);
    if (have.has(c.ext)) {
      const h = span('have', '已在池中');
      h.title = '再次勾选会用飞书里的最新内容刷新它';
      row.appendChild(h);
    }
    box.appendChild(row);
  });
  if (!imp.cands.length)
    box.appendChild(div('hint', imp.fetched ? '（空）' : ''));
  $('#impCount').textContent = imp.cands.length
    ? `勾选 ${imp.checked.size} / ${imp.cands.length}` : '';
}

async function impAdd() {
  const rows = [...imp.checked].map(i => imp.cands[i]).filter(Boolean);
  if (!rows.length) {
    toast('先勾选要加入的条目', true);
    return;
  }
  const r = await call('item.addmany', { items: rows });
  toast(`已加入 ${r.added} 条${r.updated ? `，刷新 ${r.updated} 条` : ''}`);
  await refresh();
  renderImpList();
}

// ================================================================ graph（Obsidian 风格）
// 侧栏「链路图」页签里的导航图：点 + 细线 + 下方名字，标签和条目一起画，
// 永远是全图（不再裁链路）。单击条目点 = 右边打开它；双击任意点 = 把它和
// 相连的点聚到中间、无关的淡出推到外围环上，再双击 / 「← 全部」退出。

// —— Obsidian 式力导向图（活体版） ——
// 条目一律画出来；标签=暖橙、条目=哑光灰（一眼可分）；悬停/聚焦亮 accent。
// 模拟不再一次算完：rAF 逐帧跑，加载时看得到聚拢、拖节点时邻居弹性跟随，
// 能量衰减到位自动停帧（坑 H：视图隐藏/页面不可见时循环自动退出，
// renderGraph 重进时再启）。位置按透镜缓存（ui.gpos），增量刷新不跳位。
let GG = null;   // 活体状态 {nodes, links, byId, nbr, fset, ring, hot, raf, camT}

function gHeat(a) {
  if (!GG) return;
  GG.hot = Math.max(GG.hot, a);
  if (!GG.raf) gLoop();
}

function gLoop() {
  if (!GG) return;
  GG.raf = requestAnimationFrame(() => {
    GG.raf = 0;
    // 页签切走就停帧（renderGraph 重进时再启）；页面级隐藏交给 rAF 自暂停，
    // 别在这里退出——坑 H 的预览面板 document.hidden 恒为 true
    if (!GG || $('#graphWrap').hidden) return;
    const { nodes, links } = GG;
    const N = nodes.length;
    const a = GG.hot;
    // 两个小步长比一个大步长稳
    for (let s = 0; s < 2; s++) {
      for (let i = 0; i < N; i++) {
        const ni = nodes[i];
        for (let j = i + 1; j < N; j++) {
          const nj = nodes[j];
          let dx = ni.x - nj.x, dy = ni.y - nj.y;
          let d2 = dx * dx + dy * dy;
          if (d2 < 1) {
            dx = (((i + j) % 6) - 2.5) * .4;
            dy = .4;
            d2 = dx * dx + dy * dy;
          }
          if (d2 > 320000) continue;
          const d = Math.sqrt(d2);
          const f = 1400 * ni.m * nj.m / d2 * a;
          const ux = dx / d, uy = dy / d;
          ni.vx += ux * f / ni.m;
          ni.vy += uy * f / ni.m;
          nj.vx -= ux * f / nj.m;
          nj.vy -= uy * f / nj.m;
        }
      }
      for (const l of links) {
        const dx = l.b.x - l.a.x, dy = l.b.y - l.a.y;
        const d = Math.max(1, Math.hypot(dx, dy));
        const f = .06 * (d - l.rest) * a;
        const ux = dx / d, uy = dy / d;
        l.a.vx += ux * f / l.a.m;
        l.a.vy += uy * f / l.a.m;
        l.b.vx -= ux * f / l.b.m;
        l.b.vy -= uy * f / l.b.m;
      }
      const fs = GG.fset;
      // 侧栏又高又窄：竖向向心力按 ar² 放松，团子的平衡长宽比才等于画布长宽比
      // （各向异性简谐阱里 Rx/Ry = √(ky/kx)，见 syncAspect 的注释）
      const ar2 = GG.ar2 || 1;
      // 无关点赶到取景框边上那一圈：既是"隐至四周"，又不至于飞出画布外看不见
      if (fs && ui.vb) GG.ring = Math.max(80, Math.hypot(ui.vb.w, ui.vb.h) * .38);
      for (const n of nodes) {
        if (n.fixed) {          // 拖动中的点钉死，由指针喂位置
          n.vx = n.vy = 0;
          continue;
        }
        if (!fs) {              // 常态：温和向心，整张图待在原点附近
          n.vx -= n.x * .012 * a;
          n.vy -= n.y * .012 * a * ar2;
        } else if (fs.has(n.id)) {   // 聚焦组：向心力加大，tween 到中间
          n.vx -= n.x * .05 * a;
          n.vy -= n.y * .05 * a * ar2;
        } else {                // 无关的：往外围环上赶（淡出交给 CSS）
          const d = Math.max(1, Math.hypot(n.x, n.y));
          const f = (GG.ring - d) * .012 * a;
          n.vx += (n.x / d) * f;
          n.vy += (n.y / d) * f;
        }
        n.vx *= .8;
        n.vy *= .8;
        n.x += Math.max(-16, Math.min(16, n.vx));
        n.y += Math.max(-16, Math.min(16, n.vy));
      }
    }
    // 写 DOM + 回写位置缓存
    let ke = 0;
    for (const n of nodes) {
      n.g.setAttribute('transform', `translate(${n.x},${n.y})`);
      n.gp.x = n.x;
      n.gp.y = n.y;
      ke += n.vx * n.vx + n.vy * n.vy;
    }
    for (const l of links) {
      l.ln.setAttribute('x1', l.a.x);
      l.ln.setAttribute('y1', l.a.y);
      l.ln.setAttribute('x2', l.b.x);
      l.ln.setAttribute('y2', l.b.y);
    }
    // 镜头跟拍：聚焦 / 退出聚焦后把 viewBox 逐帧 lerp 到目标取景。
    // camT 是帧数上限——聚焦组会一直微动，靠"到位判定"收不了尾。
    if (GG.camT > 0) {
      GG.camT--;
      const tgt = vbFor(GG.fset ? nodes.filter(n => GG.fset.has(n.id)) : nodes);
      if (tgt && ui.vb) {
        const k = .16;
        ui.vb = {
          x: ui.vb.x + (tgt.x - ui.vb.x) * k,
          y: ui.vb.y + (tgt.y - ui.vb.y) * k,
          w: ui.vb.w + (tgt.w - ui.vb.w) * k,
          h: ui.vb.h + (tgt.h - ui.vb.h) * k,
        };
        applyVb();
      }
    }
    GG.hot *= .985;
    const busy = nodes.some(n => n.fixed);
    if (busy || GG.camT > 0 || ke > .5 || GG.hot > .03) {
      gLoop();
    } else if (GG.autoFit) {
      // 收敛后再取一次景：初次布局时点还在往中间聚，早取的景会留一大片空白
      GG.autoFit = false;
      fit();
    }
  });
}

// 开始镜头跟拍（用户一滚轮/一拖画布就作废，见 wireGraphNav）
function camChase() {
  if (!GG) return;
  GG.camT = 75;
  gHeat(.85);
}

// 双击聚焦：ui.gfocus 只是**视觉**状态——图还是整张，聚焦组被拉到中间，
// 其余的淡出并被推到外围环上。再双击同一个点 = 退出。
function graphFocus(id) {
  ui.gfocus = ui.gfocus === id ? null : id;
  applyGraphFocus();
  camChase();
}

// 退出聚焦，回到全图。「← 全部」按钮 / 双击空白 / ESC 三条路共用。
function graphUnfocus() {
  if (!ui.gfocus && !gSticky) return false;
  ui.gfocus = null;
  gSticky = null;
  clearHL();
  applyGraphFocus();
  camChase();
  return true;
}

// 聚焦分三档：
//   核心   = 双击的那个点（.gcore）
//   一圈   = 它的直接邻居（原样亮着）
//   二圈   = 再往下的后代——「子标签底下挂的东西」（.gsub，浅一档）
// 二圈也算进 keep：向心力和镜头取景都吃 GG.fset，所以整棵子树会一起被
// tween 到中间并落进取景框，而不是被当成无关点赶到外围环上。
function focusTiersOf() {
  if (!GG || !ui.gfocus || !GG.byId[ui.gfocus]) return null;
  const core = ui.gfocus;
  const keep = new Set([core]);
  (GG.nbr[core] || []).forEach(o => keep.add(o.id));
  // 沿 parent → children 往下走（state.childrenOf 在 refresh() 里建好）。
  // 边是 DAG，用 seen 兜底防重复遍历。
  const dim = new Set();
  const seen = new Set([core]);
  const stack = [core];
  while (stack.length) {
    const cur = stack.pop();
    (state.childrenOf[cur] || []).forEach(kid => {
      if (seen.has(kid)) return;
      seen.add(kid);
      if (GG.byId[kid] && !keep.has(kid)) dim.add(kid);
      stack.push(kid);
    });
  }
  dim.forEach(id => keep.add(id));
  return { core, keep, dim };
}

function applyGraphFocus() {
  if (!GG) return;
  const t = focusTiersOf();
  const keep = t && t.keep;
  const dim = t ? t.dim : null;
  GG.fset = keep;
  GG.fdim = dim;
  $('#dag').classList.toggle('gfocused', !!t);
  GG.nodes.forEach(n => {
    n.g.classList.toggle('faded', !!t && !keep.has(n.id));
    n.g.classList.toggle('gsub', !!t && dim.has(n.id));
    n.g.classList.toggle('gcore', !!t && n.id === t.core);
  });
  GG.links.forEach(l => {
    const inside = !t || (keep.has(l.a.id) && keep.has(l.b.id));
    l.ln.classList.toggle('faded', !inside);
    l.ln.classList.toggle('gsub', !!t && inside && (dim.has(l.a.id) || dim.has(l.b.id)));
  });
  $('#graphCrumb').hidden = !t;
  if (t) {
    const near = keep.size - dim.size - 1;
    $('#crumbName').textContent = `${labelOf(t.core)} · 相连 ${near}` +
      (dim.size ? ` · 子项 ${dim.size}` : '');
  }
}

// 主区域选中变化时只挪图上的选中环，不重建图（重建会掀掉动画）
function reflectGraphSel() {
  if (!GG) return;
  GG.nodes.forEach(n => n.g.classList.toggle('focus', n.id === ui.focus));
}

// —— 单击 vs 双击 ——
// 单击延后 200ms 执行，被 dblclick 抢先就取消。非标签点单击 = 右边打开它；
// 标签点单击 = 粘性高亮它和邻居（当"预览这一簇"用），再点一次取消。
let gTapT = 0;
let gSticky = null;

function gTap(nd, fold) {
  clearTimeout(gTapT);
  // 折叠是**立刻**执行的：它要重建图，等 200ms 让 dblclick 抢没有意义，
  // 而且按着修饰键的单击本来就不会跟双击混。
  if (fold && nd.isT) {
    gTapT = 0;
    toggleFold(nd.id);
    return;
  }
  gTapT = setTimeout(() => {
    gTapT = 0;
    if (nd.isT) {
      gSticky = gSticky === nd.id ? null : nd.id;
      if (gSticky) applyHL(gSticky);
      else clearHL();
    } else {
      focusItem(nd.id);
    }
  }, 200);
}

function gDbl(nd) {
  clearTimeout(gTapT);
  gTapT = 0;
  graphFocus(nd.id);
}

// 节点图标按类型分：消息=气泡、链接=外链、文件=文档、图片=相框、
// 日程=日历、审批/任务=对勾、文字=三条线；标签仍是实心圆（当"恒星"用）。
// path 写在 ±1 的归一化坐标里、**填充**绘制（小尺寸下实心比线稿清楚得多），
// 尺寸交给 CSS 的 scale(--rb × --sc)，和圆点一样是"屏幕恒定"的。
// 用 evenodd 挖空做出"框"的效果（外框一条子路径 + 内孔一条）。
// 全部画成**线稿 + 圆头圆角**（`stroke-linecap/linejoin: round`），不是实心块——
// 圆润、克制、只有一种线宽，这才是 Anthropic 那套图形语言。描边宽度在 CSS 里
// 除掉了 scale，所以最终是恒定的屏幕像素（见坑 AB）。
const SHAPE_PATH = {
  // 一段文字：三条圆头横线
  text: 'M-.66,-.42 H.66 M-.66,.02 H.66 M-.66,.46 H.12',
  // 外链：圆角框 + 右上飞出的箭头
  url: 'M-.16,-.60 H-.66 a.22.22 0 0 0 -.22.22 V.66 a.22.22 0 0 0 .22.22'
     + ' H.62 a.22.22 0 0 0 .22-.22 V.18'
     + ' M.16,-.86 H.86 V-.16 M.86,-.86 L.02,-.02',
  // 圆角文档 + 折角 + 两行字
  file: 'M-.08,-.86 H-.52 a.24.24 0 0 0 -.24.24 V.62 a.24.24 0 0 0 .24.24'
      + ' H.52 a.24.24 0 0 0 .24-.24 V-.20 Z'
      + ' M-.08,-.86 V-.20 H.76 M-.38,.22 H.34 M-.38,.50 H.12',
  // 圆角相框 + 太阳 + 小山
  image: 'M-.62,-.70 H.62 a.24.24 0 0 1 .24.24 V.46 a.24.24 0 0 1 -.24.24'
       + ' H-.62 a.24.24 0 0 1 -.24-.24 V-.46 a.24.24 0 0 1 .24-.24 Z'
       + ' M-.28,-.30 a.13.13 0 1 0 .001,0'
       + ' M.86,.30 L.30,-.24 L-.86,.66',
  // 圆润消息气泡（Feather 的 message-circle 那种感觉）+ 左下小尾巴
  msg: 'M.82,-.04 a.84.84 0 0 1 -1.22.76 L-.86,.86 L-.66,.30'
     + ' a.84.84 0 0 1 .74-1.24 a.84.84 0 0 1 .74.94 Z',
  // 圆角日历
  event: 'M-.62,-.52 H.62 a.24.24 0 0 1 .24.24 V.60 a.24.24 0 0 1 -.24.24'
       + ' H-.62 a.24.24 0 0 1 -.24-.24 V-.28 a.24.24 0 0 1 .24-.24 Z'
       + ' M-.34,-.84 V-.28 M.34,-.84 V-.28 M-.86,.04 H.86',
  // 圆圈里的对勾 = 待办 / 审批
  check: 'M.86,-.06 v.10 a.90.90 0 1 1 -.53-.82 M-.34,.04 L-.02,.36 L.86,-.62',
};
const KIND_SHAPE = {
  tag: 'tag', text: 'text', url: 'url', file: 'file', image: 'image',
  'lark-task': 'check', 'lark-approval': 'check', 'lark-event': 'event',
  'lark-chat': 'msg', 'lark-msg': 'msg',
};
const shapeOf = k => KIND_SHAPE[k] || 'text';
// 图标得比原来的小圆点大一圈才认得出来（原来 3.2px 是个纯点）
const ITEM_RB = 5.6;

// ---- 折叠标签（默认 Ctrl+单击）----
// 折叠状态按透镜存：换一块透镜是另一套关系，折叠也该是另一套。
let foldKey = localStorage.getItem('tl.foldkey') || 'ctrl';
const foldKeyDef = () => LINK_KEYS.find(k => k.id === foldKey) || LINK_KEYS[1];
const foldKeyProp = () => foldKeyDef().prop || '__none';

function foldStoreKey() {
  return 'tl.gfold.' + (state ? state.active : '_');
}

function loadFold() {
  if (ui.gfoldSys === state.active && ui.gfold) return;
  ui.gfoldSys = state.active;
  try {
    ui.gfold = new Set(JSON.parse(localStorage.getItem(foldStoreKey()) || '[]'));
  } catch (e) {
    ui.gfold = new Set();
  }
}

function saveFold() {
  try {
    localStorage.setItem(foldStoreKey(), JSON.stringify([...ui.gfold]));
  } catch (e) { /* 配额满就算了 */ }
}

// Ctrl+单击标签：折叠 / 展开它的整棵子树。会真的少画点，所以要重建图
// （位置缓存 ui.gpos 还在，剩下的点不跳位）。
function toggleFold(id) {
  loadFold();
  if (ui.gfold.has(id)) ui.gfold.delete(id);
  else ui.gfold.add(id);
  saveFold();
  renderGraph();
  gHeat(.45);   // 少了/多了一片点，让力学重新排一下
}

function renderGraph() {
  if ($('#graphWrap').hidden) return;
  const svg = $('#dag');
  svg.innerHTML = '';
  if (GG && GG.raf) cancelAnimationFrame(GG.raf);
  GG = null;
  gSticky = null;
  linkCancel();     // DOM 要重建了，正在进行的连线会话连同橡皮筋一起作废
  clearTimeout(hlT);
  hlT = 0;
  hlCur = null;

  // 永远画整张图：标签之间的边 + 挂在标签下的条目点。
  // （聚焦是视觉状态，不再靠裁剪节点实现；只有**折叠**会真的少画点）
  // 过滤器：画得出来的标签 = 被包含的 + 只为层级而画的祖先（后者画淡一档）
  const tags = state.items.filter(n => n.kind === 'tag' && inScope(n.id));
  const tagIds = new Set(tags.map(n => n.id));

  // parent → children，折叠和分量都要用（范围外的边不算）
  const kidsOf = {};
  state.edges.forEach(e => {
    if (!inScope(e.child) || !inScope(e.parent)) return;
    (kidsOf[e.parent] = kidsOf[e.parent] || []).push(e.child);
  });

  // ---- 折叠（Ctrl+单击标签）----
  // 折起来的标签：它下面**整棵子树**都不画。子树里的点要是还挂在子树外的
  // 另一个标签 P 底下，就补一条 P—折叠标签 的合成边，让这层关系还看得见。
  loadFold();
  const folded = new Set([...ui.gfold].filter(id => tagIds.has(id)));
  const descOf = id => {                      // 某个点的全部后代（DAG，seen 兜底）
    const out = new Set();
    const stack = [id];
    const seen = new Set([id]);
    while (stack.length) {
      (kidsOf[stack.pop()] || []).forEach(k => {
        if (seen.has(k)) return;
        seen.add(k);
        out.add(k);
        stack.push(k);
      });
    }
    return out;
  };
  const hidden = new Set();
  const foldDesc = {};
  folded.forEach(t => {
    foldDesc[t] = descOf(t);
    foldDesc[t].forEach(x => hidden.add(x));
  });
  // 折叠标签自己要留着——**除非它被另一个折叠标签罩着**。
  // （先折子标签、再折父标签时，如果无脑把所有折叠标签都从 hidden 里捞回来，
  //  子标签就会赖在图上不走，看起来像"父标签折不动"。）
  folded.forEach(t => {
    const covered = [...folded].some(o => o !== t && foldDesc[o].has(t));
    if (!covered) hidden.delete(t);
  });

  const tagEdges = state.edges.filter(e =>
      tagIds.has(e.child) && tagIds.has(e.parent) &&
      !hidden.has(e.child) && !hidden.has(e.parent));   // tagIds 已经收窄过了

  const items = [...tags.filter(t => !hidden.has(t.id))];
  const itemEdges = state.edges.filter(e =>
      !tagIds.has(e.child) && tagIds.has(e.parent) && inScopeContent(e.child) &&
      !hidden.has(e.child) && !hidden.has(e.parent));
  const seenItem = new Set();
  itemEdges.forEach(e => {
    if (seenItem.has(e.child)) return;
    seenItem.add(e.child);
    const n = state.itemById[e.child];
    if (n) items.push(n);
  });
  // 被包含但一条能画的边都没接上的条目（没标签的孤点、或标签被折起来了）也要
  // 画成孤点：图是导航栏，漏掉就再也点不到了。
  state.items.forEach(n => {
    if (n.kind === 'tag' || seenItem.has(n.id) || hidden.has(n.id)) return;
    if (!inScopeContent(n.id)) return;
    seenItem.add(n.id);
    items.push(n);
  });
  const edges = [...tagEdges, ...itemEdges];

  // 合成边：被折叠藏起来的点，若还挂在别的**可见**标签下，就把那个标签和
  // 折叠标签连起来（虚线），并记下经由几个点，鼠标悬上去能看到。
  const viaEdges = [];
  const viaSeen = new Map();
  folded.forEach(t => {
    foldDesc[t].forEach(h => {
      state.edges.forEach(e => {
        if (e.child !== h || e.parent === t) return;
        if (hidden.has(e.parent) || !tagIds.has(e.parent)) return;
        const key = e.parent + '>' + t;
        if (viaSeen.has(key)) {
          viaSeen.get(key).n++;
          return;
        }
        const rec = { child: e.parent, parent: t, via: true, n: 1 };
        viaSeen.set(key, rec);
        viaEdges.push(rec);
      });
    });
  });
  edges.push(...viaEdges);   // 合成边也要进 links，否则算了半天没画出来

  $('#graphEmpty').hidden = items.length > 0;
  if (!items.length) {
    $('#graphCrumb').hidden = true;
    return;
  }

  if (ui.gposSys !== state.active) {
    ui.gpos = {};
    ui.gposSys = state.active;
  }
  const deg = {};
  edges.forEach(e => {
    deg[e.child] = (deg[e.child] || 0) + 1;
    deg[e.parent] = (deg[e.parent] || 0) + 1;
  });

  // ---- 标签的「分量」= 子树里挂着的非标签条目数（去重）----
  // 主次不该只看直接度数：一个标签下面挂了整片东西，它就是"主"的。
  // 大小按 √(w/wmax) 收着放（最大 11.5px，不会大过头），亮度同理。
  const underMemo = {};
  const itemsUnder = id => {
    if (underMemo[id]) return underMemo[id];
    const s = new Set();
    underMemo[id] = s;                        // 先占位（库层保证无环，这只是兜底）
    (kidsOf[id] || []).forEach(k => {
      if (tagIds.has(k)) itemsUnder(k).forEach(x => s.add(x));
      else s.add(k);
    });
    return s;
  };
  const weight = {};
  let wmax = 1;
  tags.forEach(t => {
    weight[t.id] = itemsUnder(t.id).size;
    if (weight[t.id] > wmax) wmax = weight[t.id];
  });

  // ---- 活体节点 ----
  const byId = {};
  let freshN = 0;
  const nodes = items.map(n => {
    const isT = n.kind === 'tag';
    const cached = ui.gpos[n.id];
    if (!cached) freshN++;
    const node = {
      id: n.id,
      item: n,
      isT,
      x: cached ? cached.x : NaN,
      y: cached ? cached.y : NaN,
      vx: 0, vy: 0,
      m: isT ? 2 + (deg[n.id] || 0) * .3 : 1,
      fixed: false,
      g: null,
      gp: cached || (ui.gpos[n.id] = { x: 0, y: 0 }),
    };
    byId[n.id] = node;
    return node;
  });
  const links = edges
    .map(e => ({ a: byId[e.child], b: byId[e.parent], e }))
    .filter(l => l.a && l.b)
    .map(l => ({ ...l, rest: l.a.isT && l.b.isT ? 110 : 62, ln: null }));
  const nbrOf = {};
  links.forEach(l => {
    (nbrOf[l.a.id] = nbrOf[l.a.id] || []).push(l.b);
    (nbrOf[l.b.id] = nbrOf[l.b.id] || []).push(l.a);
  });
  // 新点：贴到已有位置的邻居旁；再没有就按 label 哈希撒环（确定性）
  nodes.forEach(n => {
    if (!Number.isNaN(n.x)) return;
    const anchor = (nbrOf[n.id] || []).find(o => !Number.isNaN(o.x));
    if (anchor) {
      const a = (hueOf(n.item.label) / 180) * Math.PI;
      n.x = anchor.x + Math.cos(a) * 30;
      n.y = anchor.y + Math.sin(a) * 30;
    } else {
      const a = (hueOf(n.id + n.item.label) / 180) * Math.PI;
      const rr = 120 + (hueOf(n.item.label) % 160);
      n.x = Math.cos(a) * rr;
      n.y = Math.sin(a) * rr;
    }
    n.gp.x = n.x;
    n.gp.y = n.y;
  });

  // ---- 画 ----
  // 名字截断长度跟着窗格宽走：字号是屏幕恒定的，两百来像素的侧栏里
  // 12 个中文字就占掉半栏，边上的点名字直接被裁掉半截。允许占 42% 栏宽。
  const capFrac = parseFloat(localStorage.getItem('tl.gcap')) || .42;
  const capW = Math.max(5, Math.round(($('#dag').clientWidth || 260) * capFrac / 10.5));
  const gEdges = svgEl('g', {});
  const gNodes = svgEl('g', {});
  svg.appendChild(gEdges);
  svg.appendChild(gNodes);

  links.forEach(l => {
    l.ln = svgEl('line', {
      x1: l.a.x, y1: l.a.y, x2: l.b.x, y2: l.b.y,
      class: 'gedge' + (l.e.via ? ' gvia' : ''),
    });
    l.ln.dataset.child = l.e.child;
    l.ln.dataset.parent = l.e.parent;
    if (l.e.via) {
      const t = svgEl('title', {});
      t.textContent = `经由 ${l.e.n} 个被折叠的条目相连`;
      l.ln.appendChild(t);
    }
    gEdges.appendChild(l.ln);
  });

  const pending = [];   // 建好后隔一帧再写终值，让 r / fill 的过渡真的播出来
  nodes.forEach(nd => {
    const n = nd.item;
    const isT = nd.isT;
    const isFold = isT && folded.has(n.id);
    const g = svgEl('g', {
      class: 'gnode ' + (isT ? 'gtag' : 'gitem') + ' k-' + shapeOf(n.kind) +
        (isFold ? ' gfold' : '') +
        (n.id === ui.focus ? ' focus' : '') +
        (scopeStructOnly(n.id) ? ' gstruct' : '') +   // 只为显示层级画出来的祖先
        (isT && ui.ftags.includes(n.label) ? ' filteron' : ''),
      transform: `translate(${nd.x},${nd.y})`,
    });
    g.dataset.id = n.id;
    g.dataset.kind = n.kind || 'text';
    // 半径只给基数（屏幕 px）；真实尺寸由 CSS 拿 --sc 换算，缩放时点不胀缩。
    // 标签按**分量**（子树里挂了多少条目）定大小和亮度——主次一眼看得出。
    const w = isT ? (weight[n.id] || 0) / wmax : 0;
    const r = isT ? 4.5 + 7 * Math.sqrt(w) : ITEM_RB;
    g.style.setProperty('--rb', isT ? 4.5 : r);   // 起始值 = 基线，终值隔帧再写
    g.style.setProperty('--gw', 0);
    if (isT) pending.push([g, r, w]);
    // 命中块：一块透明的大方块垫在最下面（条目点半径才 3px，光靠可见圈根本点不
    // 中，侧栏里手一抖就滑走了）。用 rect 不用 circle 是为了不被那一堆
    // `.gnode … .gsym` 的 fill/r 规则波及——它只管命中，永远不该被画出来。
    g.appendChild(svgEl('rect', { class: 'ghit' }));
    // 选中环：单独一个圆，不动图形本身。以前是给图标描边 + 填成 accent，
    // 结果选中的点变成一大坨橙色，形状也认不出来了。
    g.appendChild(svgEl('circle', { class: 'gsel' }));
    // 形状按类型分（气泡/外链/文档/相框/日历/对勾）；标签是实心圆。
    // 用 path 的那几种靠 CSS scale(--rb × --sc) 撑到屏幕恒定尺寸。
    const d = SHAPE_PATH[shapeOf(n.kind)];
    g.appendChild(d ? svgEl('path', { class: 'gsym', d }) : svgEl('circle', { class: 'gsym' }));
    if (isFold) {
      const badge = svgEl('text', { class: 'gbadge' });
      badge.textContent = String((foldDesc[n.id] || new Set()).size);
      g.appendChild(badge);
    }
    const cap = Math.min(isT ? 18 : 12, capW);
    const label = n.label.length > cap ? n.label.slice(0, cap) + '…' : n.label;
    const txt = svgEl('text', {});
    txt.textContent = label;
    g.appendChild(txt);
    const tt = svgEl('title', {});
    const kids = (state.childrenOf[n.id] || []).length;
    const foldMod = foldKeyDef().label;
    tt.textContent = n.label + '\n' + kindOf(n.kind).t + (isT
      ? ` · 直接挂 ${kids} 项 · 子树 ${weight[n.id] || 0} 项` +
        (isFold ? `\n已折叠（藏了 ${(foldDesc[n.id] || new Set()).size} 个）· ${foldMod}+单击展开`
                : `\n单击 = 高亮这一簇 · 双击 = 聚到中间 · ${foldMod}+单击 = 折叠 · 拖动 = 摆位置` +
                  `\n拖到左边「透镜」栏 = 拿它当透镜`)
      : '\n单击 = 在右边打开 · 双击 = 聚到中间 · 拖动 = 摆位置');
    g.appendChild(tt);
    nd.g = g;
    wireNodeDrag(g, nd);
    g.addEventListener('dblclick', ev => {
      ev.preventDefault();
      ev.stopPropagation();
      gDbl(nd);
    });
    g.addEventListener('contextmenu', ev => {
      ev.preventDefault();
      ev.stopPropagation();
      if (gLink) {
        linkCancel();
        return;
      }
      openMenu(ev.clientX, ev.clientY, graphNodeMenu(nd));
    });
    g.addEventListener('mouseenter', () => highlight(n.id, true));
    g.addEventListener('mouseleave', () => highlight(n.id, false));
    gNodes.appendChild(g);
  });

  // 分量决定的大小/亮度隔一帧再写：DOM 刚插进去时写终值不会有过渡，
  // 隔帧写才看得到「长大 + 变亮」的那一下 tween。
  if (pending.length) {
    requestAnimationFrame(() => pending.forEach(([g, r, w]) => {
      g.style.setProperty('--rb', r);
      g.style.setProperty('--gw', w.toFixed(3));
    }));
  }

  GG = {
    nodes, links, byId, nbr: nbrOf,
    fset: null, fdim: null, ring: 200 + nodes.length * 4,
    hot: 0, raf: 0, camT: 0, autoFit: false, ar: 1, ar2: 1,
  };
  syncAspect();
  applyGraphFocus();   // 重建后把 ui.gfocus 的聚焦状态套回去
  // 全新图从撒点态热启动（看得到聚拢）；老图只轻微松弛
  gHeat(freshN === nodes.length ? 1 : freshN ? .5 : .12);

  if (!ui.vb) {
    // 全新图先粗跑几拍再取景，别对着撒点环取景
    if (freshN === nodes.length) for (let i = 0; i < 60; i++) gSyncTick();
    fit();
    GG.autoFit = true;   // 静下来后 gLoop 会再取一次景，收敛后的团才是最终大小
  }
  applyVb();
}

// 同步跑一拍（fit 取景前预热用），复用 gLoop 的力学但不写 DOM
function gSyncTick() {
  if (!GG) return;
  const { nodes, links } = GG;
  const N = nodes.length;
  for (let i = 0; i < N; i++)
    for (let j = i + 1; j < N; j++) {
      const ni = nodes[i], nj = nodes[j];
      let dx = ni.x - nj.x, dy = ni.y - nj.y;
      let d2 = dx * dx + dy * dy;
      if (d2 < 1) { dx = .5; dy = .5; d2 = .5; }
      if (d2 > 320000) continue;
      const d = Math.sqrt(d2);
      const f = 1400 * ni.m * nj.m / d2;
      const ux = dx / d, uy = dy / d;
      ni.vx += ux * f / ni.m; ni.vy += uy * f / ni.m;
      nj.vx -= ux * f / nj.m; nj.vy -= uy * f / nj.m;
    }
  for (const l of links) {
    const dx = l.b.x - l.a.x, dy = l.b.y - l.a.y;
    const d = Math.max(1, Math.hypot(dx, dy));
    const f = .06 * (d - l.rest);
    const ux = dx / d, uy = dy / d;
    l.a.vx += ux * f / l.a.m; l.a.vy += uy * f / l.a.m;
    l.b.vx -= ux * f / l.b.m; l.b.vy -= uy * f / l.b.m;
  }
  const ar2 = GG.ar2 || 1;
  for (const n of nodes) {
    n.vx = (n.vx - n.x * .012) * .8;
    n.vy = (n.vy - n.y * .012 * ar2) * .8;
    n.x += Math.max(-16, Math.min(16, n.vx));
    n.y += Math.max(-16, Math.min(16, n.vy));
    n.gp.x = n.x; n.gp.y = n.y;
  }
}

// 拖节点（Obsidian 手感）：钉住被拖的点、把模拟加热，邻居弹性跟随；
// 松手降温回弹收敛。位移 <4px 算点击。mousedown 停传播防画布平移。
function wireNodeDrag(g, nd) {
  g.addEventListener('mousedown', ev => {
    if (ev.button !== 0) return;
    // 连线优先：会话进行中点谁就是选谁当目标；按住快捷键按下 = 从这个点起线
    if (gLink) {
      ev.stopPropagation();
      ev.preventDefault();
      linkHit(nd);
      return;
    }
    if (gArmed || ev[linkKeyProp()]) {
      ev.stopPropagation();
      ev.preventDefault();
      startLink(nd, ev);
      return;
    }
    ev.stopPropagation();
    ev.preventDefault();
    const svg = $('#dag');
    const fold = !!ev[foldKeyProp()];   // 按下那一刻记住修饰键，松手时才用得上
    let last = { x: ev.clientX, y: ev.clientY };
    let moved = false;
    let overLens = false;   // 指针拖出画布、悬在透镜栏上了
    const mm = e2 => {
      if (!ui.vb) return;
      if (!moved && Math.hypot(e2.clientX - last.x, e2.clientY - last.y) < 4) return;
      moved = true;
      nd.fixed = true;
      // 图上的点是 SVG，吃不到 HTML5 拖放，所以拖出画布这件事得自己命中：
      // 悬到「透镜」栏上 = 拿它新建一个过滤器。
      const onLens = !!document.elementFromPoint(e2.clientX, e2.clientY)
          ?.closest('#secLens');
      if (onLens !== overLens) {
        overLens = onLens;
        $('#secLens')?.classList.toggle('dropinto', onLens);
        dragTip(onLens ? '用「' + nd.item.label + '」新建一个过滤器' : null);
      }
      if (overLens) {
        // 悬在栏上时点不再跟着跑：不然一松手节点被甩到画布外面去了
        last = { x: e2.clientX, y: e2.clientY };
        moveDragTip(e2.clientX, e2.clientY);
        return;
      }
      const rc = svg.getBoundingClientRect();
      nd.x += ((e2.clientX - last.x) / rc.width) * ui.vb.w;
      nd.y += ((e2.clientY - last.y) / rc.height) * ui.vb.h;
      last = { x: e2.clientX, y: e2.clientY };
      nd.g.setAttribute('transform', `translate(${nd.x},${nd.y})`);
      gHeat(.55);   // 邻居弹性跟随
    };
    const mu = async () => {
      window.removeEventListener('mousemove', mm);
      window.removeEventListener('mouseup', mu);
      nd.fixed = false;
      if (overLens) {
        $('#secLens')?.classList.remove('dropinto');
        dragTip(null);
        gHeat(.25);
        try {
          await newLens([nd.item.id]);
        } catch (e) { /* call() 已 toast */ }
        return;
      }
      if (moved) gHeat(.25);   // 松手回弹收敛
      else gTap(nd, fold);     // 位移不够算点击：延后 200ms，等 dblclick 抢
    };
    window.addEventListener('mousemove', mm);
    window.addEventListener('mouseup', mu);
  });
}

// ---------------------------------------------------------------- 连线模式
// 把一个节点归到某个**标签**底下 = 加一条边 {child: 源, parent: 目标标签}。
// 父端必须是标签（库层硬约束），所以模式下非标签点一律变淡且不可点，标签点亮起。
// 两条入口：节点右键「连线…」，或按住快捷键（默认 Alt）直接在图上按下某个点。
// 两种手势都收：拖到标签上松手（拖放式），或起线后再点一下标签（点—点式）。

const LINK_KEYS = [
  { id: 'alt', label: 'Alt', prop: 'altKey', key: 'Alt' },
  { id: 'ctrl', label: 'Ctrl', prop: 'ctrlKey', key: 'Control' },
  { id: 'shift', label: 'Shift', prop: 'shiftKey', key: 'Shift' },
  { id: 'none', label: '关闭（只走右键菜单）', prop: '', key: '' },
];
let linkKey = localStorage.getItem('tl.linkkey') || 'alt';
let gArmed = false;   // 快捷键按住 = 预备态（图已变样，还没选源点）
let gLink = null;     // { src, ln, tgt, t0, x0, y0, moved } 活跃会话

function linkKeyDef() {
  return LINK_KEYS.find(k => k.id === linkKey) || LINK_KEYS[0];
}
function linkKeyProp() {
  return linkKeyDef().prop || '__none';
}

// client 坐标 → svg 用户坐标（滚轮缩放/平移用的是同一条公式）
function svgPt(ev) {
  const svg = $('#dag');
  const r = svg.getBoundingClientRect();
  if (!ui.vb || !r.width || !r.height) return { x: 0, y: 0 };
  return {
    x: ui.vb.x + ((ev.clientX - r.left) / r.width) * ui.vb.w,
    y: ui.vb.y + ((ev.clientY - r.top) / r.height) * ui.vb.h,
  };
}

// 预备态：光按住快捷键就把图切成连线的样子（用户一眼看到「现在能连谁」）
function linkArm(on) {
  if (gLink) return;
  on = !!on && linkKey !== 'none' && !$('#graphWrap').hidden;
  if (gArmed === on) return;
  gArmed = on;
  $('#dag').classList.toggle('linkmode', on);
  $('#linkHint').hidden = !on;
  if (on) {
    clearHL();     // 悬停留下的 dim 会跟连线的明暗打架
    $('#linkHint').textContent = '连线：在一个点上按下，拖到标签上松手';
  }
}

function startLink(nd, ev) {
  linkCancel();
  const svg = $('#dag');
  const ln = svgEl('line', {
    x1: nd.x, y1: nd.y, x2: nd.x, y2: nd.y, class: 'glink',
  });
  svg.appendChild(ln);          // 最后一个子节点 = 画在最上面
  gLink = {
    src: nd, ln, tgt: null, t0: Date.now(), moved: false,
    x0: ev ? ev.clientX : null, y0: ev ? ev.clientY : null,
  };
  gArmed = false;
  svg.classList.add('linkmode');
  svg.classList.add('linking');   // 源点已定：非标签点这才淡出并交出事件
  nd.g.classList.add('lsrc');
  $('#linkHint').hidden = false;
  $('#linkHint').textContent = `把「${nd.item.label}」归到哪个标签下？点标签 · Esc 取消`;
  window.addEventListener('mousemove', linkMove, true);
  window.addEventListener('mousedown', linkDown, true);
  window.addEventListener('mouseup', linkUp, true);
}

// 会话期间鼠标事件全在捕获阶段接管：节点拖拽和画布平移都不该被触发
function linkMove(ev) {
  if (!gLink) return;
  ev.stopPropagation();
  const p = svgPt(ev);
  gLink.ln.setAttribute('x2', p.x);
  gLink.ln.setAttribute('y2', p.y);
  if (gLink.x0 == null) {
    gLink.x0 = ev.clientX;
    gLink.y0 = ev.clientY;
  } else if (Math.hypot(ev.clientX - gLink.x0, ev.clientY - gLink.y0) > 5) {
    gLink.moved = true;
  }
  setLinkTarget(linkNodeAt(ev));
}

function linkDown(ev) {
  if (!gLink) return;
  ev.stopPropagation();
  ev.preventDefault();
  if (ev.button !== 0) {          // 右键 = 取消（contextmenu 那边也兜了一道）
    linkCancel();
    return;
  }
  const nd = linkNodeAt(ev);
  if (nd) linkHit(nd);
  else linkCancel();              // 空白处按下 = 放弃这次连线
}

function linkUp(ev) {
  if (!gLink) return;
  ev.stopPropagation();
  ev.preventDefault();
  // 拖放式：真的拖出去了、且松手时压在合法标签上才算数。
  // 起线那一下的 mouseup（没动、几十毫秒内）必须吞掉，否则线还没画就结束了。
  if (!gLink.moved && Date.now() - gLink.t0 < 180) return;
  const nd = linkNodeAt(ev);
  if (nd && gLink.moved) linkHit(nd);
  else if (!nd && gLink.moved) linkCancel();   // 拖到空白松手 = 取消
}

// 指针底下那个节点（elementFromPoint 走的是真实命中测试，和 CSS 的
// pointer-events 一致——淡出的非标签点不会被选中）
function linkNodeAt(ev) {
  const el = document.elementFromPoint(ev.clientX, ev.clientY);
  const g = el && el.closest && el.closest('#dag .gnode');
  if (!g || !GG) return null;
  const nd = GG.byId[g.dataset.id];
  if (!nd || !nd.isT) return null;               // 只有标签能当父端
  if (gLink && nd.id === gLink.src.id) return null;
  return nd;
}

function setLinkTarget(nd) {
  if (!gLink || gLink.tgt === nd) return;
  if (gLink.tgt) gLink.tgt.g.classList.remove('ltgt');
  gLink.tgt = nd;
  if (nd) nd.g.classList.add('ltgt');
}

async function linkHit(nd) {
  if (!gLink) return;
  const src = gLink.src;
  const tgt = nd && nd.isT && nd.id !== src.id ? nd : null;
  if (!tgt) {
    linkCancel();
    return;
  }
  linkCancel();
  try {
    await call('edge.add', { child: src.id, parent: tgt.id });
    toast(`「${src.item.label}」已归到「${tgt.item.label}」下`);
    await refresh();
  } catch (e) { /* 成环等错误由 call() 弹 toast */ }
}

function linkCancel() {
  linkArm(false);
  if (!gLink) return;
  window.removeEventListener('mousemove', linkMove, true);
  window.removeEventListener('mousedown', linkDown, true);
  window.removeEventListener('mouseup', linkUp, true);
  if (gLink.ln.parentNode) gLink.ln.remove();
  gLink.src.g.classList.remove('lsrc');
  if (gLink.tgt) gLink.tgt.g.classList.remove('ltgt');
  gLink = null;
  $('#dag').classList.remove('linkmode', 'linking');
  $('#linkHint').hidden = true;
}

// 图上的节点右键菜单 = 「连线…」+ 原来那套（侧栏行的菜单不受影响）
function graphNodeMenu(nd) {
  const hint = linkKey === 'none' ? '' : `（按住 ${linkKeyDef().label} 拖也行）`;
  return [
    { label: `连线…${hint}`, fn: () => startLink(nd) },
    '-',
    ...(nd.isT ? tagMenuEntries(nd.item) : itemMenu(nd.item)),
  ];
}

// 图上空白处的右键菜单：导航两项 + 连线快捷键设置
function graphBgMenu() {
  loadFold();
  return [
    ...blankMenuEntries(),
    '-',
    ui.gfocus ? { label: '← 返回全部', fn: () => graphUnfocus() } : null,
    {
      label: '适应视图', fn: () => {
        if (GG) GG.camT = 0;
        fit();
      },
    },
    ui.gfold && ui.gfold.size
      ? { label: `展开全部标签（${ui.gfold.size} 个折叠中）`, fn: () => {
          ui.gfold.clear();
          saveFold();
          renderGraph();
          gHeat(.45);
        } }
      : null,
    '-',
    { label: '连线快捷键', sub: modKeySub('link') },
    { label: '折叠快捷键', sub: modKeySub('fold') },
    { label: '全部设置…', fn: () => openSettings('keys') },
  ].filter(Boolean);
}

// 修饰键选择子菜单（连线 / 折叠共用）。两者不许撞：撞了就把另一个让开。
function modKeySub(which) {
  return () => LINK_KEYS.map(k => ({
    label: k.label,
    checked: (which === 'link' ? linkKey : foldKey) === k.id,
    keep: true,
    fn: () => {
      setModKey(which, k.id);
      linkArm(false);
    },
  }));
}

function setModKey(which, id) {
  if (which === 'link') {
    linkKey = id;
    if (id !== 'none' && foldKey === id) {   // 撞了：折叠让开
      foldKey = LINK_KEYS.find(k => k.id !== id && k.id !== 'none').id;
      localStorage.setItem('tl.foldkey', foldKey);
      toast(`折叠键与连线键冲突，已把折叠改成 ${foldKeyDef().label}`);
    }
    localStorage.setItem('tl.linkkey', linkKey);
  } else {
    foldKey = id;
    if (id !== 'none' && linkKey === id) {
      linkKey = LINK_KEYS.find(k => k.id !== id && k.id !== 'none').id;
      localStorage.setItem('tl.linkkey', linkKey);
      toast(`连线键与折叠键冲突，已把连线改成 ${linkKeyDef().label}`);
    }
    localStorage.setItem('tl.foldkey', foldKey);
  }
}

// 悬停 / 粘性单击都走这里：id 那一簇亮起，其余整体压暗。
// hlCur 记住当前高亮的是谁——重复调用直接返回，省掉整图 querySelectorAll。
let hlCur = null;
let hlT = 0;

function applyHL(id) {
  clearTimeout(hlT);
  hlT = 0;
  if (hlCur === id) return;
  hlCur = id;
  const near = new Set([id]);
  state.edges.forEach(e => {
    if (e.child === id) near.add(e.parent);
    if (e.parent === id) near.add(e.child);
  });
  document.querySelectorAll('#dag .gnode').forEach(g => {
    g.classList.toggle('hl', near.has(g.dataset.id));
  });
  document.querySelectorAll('#dag line.gedge').forEach(p => {
    p.classList.toggle('hl', p.dataset.child === id || p.dataset.parent === id);
  });
  $('#dag').classList.add('dim');
}

function clearHL() {
  clearTimeout(hlT);
  hlT = 0;
  hlCur = null;
  document.querySelectorAll('#dag .hl').forEach(el => el.classList.remove('hl'));
  $('#dag').classList.remove('dim');
}

// 移开鼠标不立刻熄灭：窄侧栏里两个点挨得近，指针从一个滑到另一个的空档会让
// 整图 dim 闪一下。延后 90ms，期间进了别的点就直接换簇（applyHL 会清计时器）。
function highlight(id, on) {
  if (!state.itemById[id]) return;
  if (gLink || gArmed) return;   // 连线模式自己管明暗，别再叠一层 dim
  if (on) {
    applyHL(id);
    return;
  }
  clearTimeout(hlT);
  hlT = setTimeout(() => {
    hlT = 0;
    if (gSticky) applyHL(gSticky);   // 移开鼠标回到粘性高亮那一簇
    else clearHL();
  }, 90);
}

// 一组节点的取景框。
// 补白按**屏幕像素**给，不是 svg 单位——点和字的大小恒定为屏幕像素（--sc），
// 所以留白也该是恒定的屏幕边距。写成 svg 单位的话，图小的时候常数补白就成了
// 主要成分（v2.9 实测团子 151 单位、补白 76 单位 = 50%），团子被挤成中间一坨。
// 反解：vb.w = raw.w / (1 - (padL+padR)/W)，因为 sc = vb.w / W。
function vbFor(list) {
  if (!list || !list.length) return null;
  let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  list.forEach(q => {
    x0 = Math.min(x0, q.x);
    y0 = Math.min(y0, q.y);
    x1 = Math.max(x1, q.x);
    y1 = Math.max(y1, q.y);
  });
  const svg = $('#dag');
  const W = svg.clientWidth, H = svg.clientHeight;
  // 屏幕边距：左右各 22（点 + 一点名字余量；超长名字允许被裁，保住竖向利用率）、
  // 上 12（面包屑条露头时再让开 28）、下 28（名字挂在点下面 11px + 字高）
  const padX = 44;
  const padT = 12 + ($('#graphCrumb').hidden ? 0 : 28);
  const padB = 28;
  const vb = { x: x0, y: y0, w: Math.max(0, x1 - x0), h: Math.max(0, y1 - y0) };
  const grow = (span, pad, avail) => {
    const k = 1 - pad / Math.max(1, avail);
    return k > .25 ? span / k : span + pad * 2;   // 极窄窗格兜底，防除零/翻负
  };
  if (W > 0) {
    const w = grow(vb.w, padX, W);
    vb.x -= (w - vb.w) / 2;
    vb.w = w;
  }
  if (H > 0) {
    const h = grow(vb.h, padT + padB, H);
    vb.y -= (h - vb.h) * (padT / (padT + padB));   // 上下补白不对称，按比例分
    vb.h = h;
  }
  const MINW = 120;   // 只防单点时的极端放大；点大小不随缩放变，放大不难看
  if (vb.w < MINW) {
    vb.x -= (MINW - vb.w) / 2;
    vb.w = MINW;
  }
  // 收尾把长宽比追平画布（力学已经把团子长成这个比例了，这里通常只微调）。
  // 先判哪一边是限制项，两边都能从 vb.w>0 推出来——单点时 vb.h 是 0，走这一支
  // 正好把高度撑出来，不会留个 0 高的 viewBox。
  if (W > 0 && H > 0) {
    const ar = W / H;
    if (vb.w / ar >= vb.h) {
      const h = vb.w / ar;
      vb.y -= (h - vb.h) / 2;
      vb.h = h;
    } else {
      const w = vb.h * ar;
      vb.x -= (w - vb.w) / 2;
      vb.w = w;
    }
  }
  return vb;
}

// 画布长宽比喂给力学：侧栏是竖条，向心力得按比例松开竖向，团子才铺得满。
// 用的是 **ar 的平方**——各向异性简谐阱里一堆互斥的点，平衡半轴满足
// Rx/Ry = √(ky/kx)。想要 Rx/Ry = ar 就得 ky = kx·ar²；只乘一次 ar 的话团子
// 长宽比只有 √ar，偏宽偏矮，取景时竖向必然补一大截白（v2.9 的「团子卡在中间」）。
function syncAspect() {
  if (!GG) return;
  const svg = $('#dag');
  if (!svg.clientWidth || !svg.clientHeight) return;
  GG.ar = Math.max(.25, Math.min(4, svg.clientWidth / svg.clientHeight));
  GG.ar2 = Math.max(.12, Math.min(6, GG.ar * GG.ar));
}

// 侧栏宽高变了（拖宽 / 窗口缩放 / 上面几栏展开收起）：保住用户的取景中心和缩放，
// 只把 viewBox 的长宽比追平画布，不然会出现单边留白或者裁掉半边点。
function reframe() {
  const svg = $('#dag');
  if (!GG || !ui.vb || $('#graphWrap').hidden) return;
  const w = svg.clientWidth, h = svg.clientHeight;
  if (!w || !h) return;
  const wasAr = GG.ar;
  syncAspect();
  if (Math.abs(GG.ar - wasAr) > .04) { GG.autoFit = true; gHeat(.4); }   // 比例变了重新长开
  const cy = ui.vb.y + ui.vb.h / 2;
  const nh = ui.vb.w * h / w;
  ui.vb = { x: ui.vb.x, y: cy - nh / 2, w: ui.vb.w, h: nh };
  applyVb();
}

function fit() {
  if (!GG) return;
  const vb = vbFor(GG.fset ? GG.nodes.filter(n => GG.fset.has(n.id)) : GG.nodes);
  if (!vb) return;
  ui.vb = vb;
  applyVb();
}

function applyVb() {
  if (!ui.vb) return;
  const svg = $('#dag');
  svg.setAttribute('viewBox', `${ui.vb.x} ${ui.vb.y} ${ui.vb.w} ${ui.vb.h}`);
  // Obsidian 手感：缩放只把点之间的距离拉开，点/字/线本身恒定为屏幕像素。
  // --sc = 一个屏幕像素折算多少 svg 单位，尺寸全在 CSS 里乘它。
  // 侧栏只有两百来像素宽，靠 svg 单位定尺寸会把字缩到看不见——所以必须这样算。
  if (svg.clientWidth > 0) {
    const sc = ui.vb.w / svg.clientWidth;
    svg.style.setProperty('--sc', sc.toFixed(4));
    // 缩得太远时点挤成一团，名字先淡掉（聚焦簇例外，见 #dag.gfocused）
    svg.style.setProperty('--lblo', Math.max(0, Math.min(1, 2.6 - sc)).toFixed(2));
  }
}

function wireGraphNav() {
  const svg = $('#dag');
  svg.addEventListener('wheel', ev => {
    if (!ui.vb) return;
    ev.preventDefault();
    if (GG) GG.camT = 0;   // 用户自己动镜头了，跟拍作废
    const k = ev.deltaY > 0 ? 1.15 : 1 / 1.15;
    const r = svg.getBoundingClientRect();
    const mx = ui.vb.x + ((ev.clientX - r.left) / r.width) * ui.vb.w;
    const my = ui.vb.y + ((ev.clientY - r.top) / r.height) * ui.vb.h;
    ui.vb = {
      x: mx - (mx - ui.vb.x) * k, y: my - (my - ui.vb.y) * k,
      w: ui.vb.w * k, h: ui.vb.h * k,
    };
    applyVb();
  }, { passive: false });
  let drag = null;
  svg.addEventListener('mousedown', ev => {
    if (gLink || ev.target.closest('.gnode')) return;
    drag = { x: ev.clientX, y: ev.clientY, vx: ui.vb ? ui.vb.x : 0, vy: ui.vb ? ui.vb.y : 0 };
  });
  // 点画布空白 = 取消粘性高亮（跟 Obsidian 一样）
  svg.addEventListener('click', ev => {
    if (ev.target.closest('.gnode') || !gSticky) return;
    gSticky = null;
    clearHL();
  });
  // 双击空白 = 退出聚焦回到全图（跟「← 全部」同一条路径）。
  // 节点自己的 dblclick 已经 stopPropagation，不会走到这儿。
  svg.addEventListener('dblclick', ev => {
    if (gLink || ev.target.closest('.gnode')) return;
    ev.preventDefault();
    graphUnfocus();
  });
  // 空白右键：导航两项 + 连线快捷键设置（节点自己的 contextmenu 已停传播）
  svg.addEventListener('contextmenu', ev => {
    if (ev.target.closest('.gnode')) return;
    ev.preventDefault();
    ev.stopPropagation();
    if (gLink) {
      linkCancel();
      return;
    }
    openMenu(ev.clientX, ev.clientY, graphBgMenu());
  });
  window.addEventListener('mousemove', ev => {
    if (!drag || !ui.vb) return;
    if (GG) GG.camT = 0;
    const r = svg.getBoundingClientRect();
    ui.vb.x = drag.vx - ((ev.clientX - drag.x) / r.width) * ui.vb.w;
    ui.vb.y = drag.vy - ((ev.clientY - drag.y) / r.height) * ui.vb.h;
    applyVb();
  });
  window.addEventListener('mouseup', () => (drag = null));
}

// ================================================================ 底栏 + 设置台
// 照 CC desktop 的形态：侧栏底部一条身份横栏（图标 + 主/次文案 + ⌄），
// 右侧几个小动作；点横栏向上弹菜单，「设置」开一个左导航右内容的设置台。

function toggleTheme(to) {
  const cur = to || (document.documentElement.dataset.theme === 'light' ? 'dark' : 'light');
  document.documentElement.dataset.theme = cur;
  localStorage.setItem('tl.theme', cur);
  renderGraph();   // 节点色带主题
  refreshSideBottom();
}

function switchView(v) {
  if (ui.view === v) return;
  ui.view = v;
  localStorage.setItem('tl.view', v);
  if (v === 'dag') ui.vb = null;
  renderPool();
}

function refreshSideBottom() {
  const sub = $('#sbSub');
  if (!sub) return;
  sub.textContent = (shellHost() ? '原生壳 · ' : '浏览器 · ') + location.host;
}

function sideBottomMenu() {
  return [
    { label: `设置        ${keyBinds.settings || ''}`, fn: () => openSettings() },
    { label: '外观', sub: () => ['dark', 'light'].map(t => ({
        label: t === 'dark' ? '深色' : '浅色',
        checked: (document.documentElement.dataset.theme || 'dark') === t,
        keep: true,
        fn: () => toggleTheme(t),
      })) },
    { label: '链路图设置…', fn: () => openSettings('graph') },
    '-',
    { label: '数据与存储…', fn: () => openSettings('data') },
    { label: '这是什么…', fn: () => ($('#help').hidden = false) },
    '-',
    { label: '重新连接服务', fn: () => refresh().then(() => toast('已重新连接')) },
  ];
}

// ---- 设置台 ----
const SET_SECTIONS = [
  { id: 'general', group: '设置', name: '通用' },
  { id: 'look', group: '设置', name: '外观' },
  { id: 'keys', group: '设置', name: '快捷键' },
  { id: 'graph', group: '设置', name: '链路图' },
  { id: 'lark', group: '设置', name: '飞书' },
  { id: 'data', group: '数据', name: '存储' },
  { id: 'about', group: '数据', name: '关于' },
];
let setCur = 'general';
let setCapture = null;   // 正在录制的绑定 id

function openSettings(section) {
  setCur = section || setCur;
  setCapture = null;
  $('#settings').hidden = false;
  $('#setSearch').value = '';
  renderSettings();
}

function closeSettings() {
  setCapture = null;
  $('#settings').hidden = true;
}

function renderSettings() {
  const q = $('#setSearch').value.trim().toLowerCase();
  const nav = $('#setNavList');
  nav.innerHTML = '';
  let lastGroup = '';
  const shown = SET_SECTIONS.filter(s => !q || s.name.toLowerCase().includes(q) ||
      s.id.includes(q) || KEYMAP.some(k => s.id === 'keys' && k.name.toLowerCase().includes(q)));
  shown.forEach(s => {
    if (s.group !== lastGroup) {
      lastGroup = s.group;
      nav.appendChild(div('set-grp', s.group));
    }
    const b = btn('set-nav' + (s.id === setCur ? ' on' : ''), s.name, () => {
      setCur = s.id;
      renderSettings();
    });
    nav.appendChild(b);
  });
  if (shown.length && !shown.some(s => s.id === setCur)) {
    setCur = shown[0].id;
    return renderSettings();
  }
  const body = $('#setBody');
  body.innerHTML = '';
  (SET_BODY[setCur] || (() => {}))(body);
}

// 一节里的一行：标题 + 说明在左，控件在右（CC desktop 的排法）
function setRow(box, title, desc, control) {
  const r = div('set-row');
  const l = div('set-rl');
  l.appendChild(div('set-rt', title));
  if (desc) l.appendChild(div('set-rd', desc));
  r.appendChild(l);
  const rr = div('set-rc');
  if (control) rr.appendChild(control);
  r.appendChild(rr);
  box.appendChild(r);
  return r;
}

function setHead(box, t) {
  box.appendChild(div('set-head', t));
}

function mkSeg(opts, cur, onPick) {
  const s = div('seg');
  opts.forEach(o => {
    const b = btn(o.v === cur ? 'on' : '', o.t, () => onPick(o.v));
    s.appendChild(b);
  });
  return s;
}

function mkChk(checked, onChange) {
  const l = document.createElement('label');
  l.className = 'chk';
  const i = document.createElement('input');
  i.type = 'checkbox';
  i.checked = checked;
  i.addEventListener('change', () => onChange(i.checked));
  l.appendChild(i);
  return l;
}

const SET_BODY = {
  general(box) {
    setHead(box, '通用');
    setRow(box, '侧栏宽度', '拖侧栏右缘可以调；这里一键复原成 272px',
        btn('mini', '复原 272px', () => {
          $('#side').style.width = '272px';
          localStorage.setItem('tl.sidew', 272);
          reframe();
        }));
  },
  look(box) {
    setHead(box, '外观');
    setRow(box, '主题', '深色是默认；浅色配套调过图和消息流的配色',
        mkSeg([{ v: 'dark', t: '深色' }, { v: 'light', t: '浅色' }],
              document.documentElement.dataset.theme || 'dark', v => {
                toggleTheme(v);
                renderSettings();
              }));
    setRow(box, '动效', '跟随系统的「减少动态效果」设置；这里能强制关掉',
        mkSeg([{ v: '', t: '系统' }, { v: '1', t: '减少' }],
              localStorage.getItem('tl.reduce') || '', v => {
                localStorage.setItem('tl.reduce', v);
                document.documentElement.classList.toggle('reduce', v === '1');
                renderSettings();
              }));
  },
  keys(box) {
    setHead(box, '快捷键');
    box.appendChild(div('set-note',
        '点右边的按键框，然后按下你想用的组合。撞了会提示，不会静默覆盖。'));
    let lastG = '';
    KEYMAP.forEach(k => {
      if (k.group !== lastG) {
        lastG = k.group;
        box.appendChild(div('set-sub', k.group));
      }
      const wrap = div('set-keys');
      const kb = btn('keycap' + (setCapture === k.id ? ' cap' : ''),
          setCapture === k.id ? '按下按键…' : (keyBinds[k.id] || '未绑定'), () => {
            setCapture = setCapture === k.id ? null : k.id;
            renderSettings();
          });
      wrap.appendChild(kb);
      if (keyBinds[k.id] !== k.def) {
        wrap.appendChild(btn('ghost micro', '恢复', () => {
          keyBinds[k.id] = k.def;
          saveKeys();
          renderSettings();
        }));
      }
      setRow(box, k.name, '', wrap);
    });
    box.appendChild(div('set-sub', '图上的修饰键'));
    box.appendChild(div('set-note',
        '这两个不是和弦，是"按住不放"的修饰键：按住就进入对应模式。'));
    setRow(box, '连线（按住 + 拖节点）', '把一个条目归到某个标签底下',
        mkSeg(LINK_KEYS.map(k => ({ v: k.id, t: k.label })), linkKey, v => {
          setModKey('link', v);
          renderSettings();
        }));
    setRow(box, '折叠（按住 + 单击标签）', '收起这个标签底下的整棵子树',
        mkSeg(LINK_KEYS.map(k => ({ v: k.id, t: k.label })), foldKey, v => {
          setModKey('fold', v);
          renderSettings();
        }));
    setRow(box, '', '', btn('mini', '全部恢复默认', async () => {
      const yes = await askYes('恢复所有快捷键的默认值？', '包括图上的两个修饰键。');
      if (!yes) return;
      localStorage.removeItem('tl.keys');
      loadKeys();
      setModKey('link', 'alt');
      setModKey('fold', 'ctrl');
      renderSettings();
      toast('已恢复默认');
    }));
  },
  graph(box) {
    setHead(box, '链路图');
    setRow(box, '名字截断', '字号是屏幕恒定的；名字允许占窗格宽度的这个比例',
        mkSeg([{ v: '.32', t: '短' }, { v: '.42', t: '中' }, { v: '.58', t: '长' }],
              localStorage.getItem('tl.gcap') || '.42', v => {
                localStorage.setItem('tl.gcap', v);
                renderGraph();
                renderSettings();
              }));
    loadFold();
    setRow(box, '折叠中的标签', ui.gfold && ui.gfold.size
        ? `当前有 ${ui.gfold.size} 个标签是折叠的` : '当前没有折叠的标签',
        btn('mini', '全部展开', () => {
          loadFold();
          ui.gfold.clear();
          saveFold();
          renderGraph();
          renderSettings();
        }));
    setRow(box, '重新取景', '把镜头拉回到能看见全部节点',
        btn('mini', '适应视图', () => {
          if (GG) GG.camT = 0;
          fit();
        }));
  },
  lark(box) {
    setHead(box, '飞书');
    setRow(box, '自动加载图片', '默认关：消息里的图先显示成占位块，点一下才下载。'
        + '打开后进入视野就自动拉（存 assets/lark/，按 file-key 去重）',
        mkChk(larkAutoImg(), v => {
          localStorage.setItem('tl.autoimg', v ? '1' : '');
          if (!$('#viewLark').hidden) renderLarkMsgs();
        }));
    const warm = [...lkCache.values()].filter(c => c.pin).length;
    setRow(box, '预热缓存', `池子里的飞书条目会提前拉好，点它们时瞬间打开（当前常驻 ${warm} 个会话）`,
        btn('mini', '清空缓存', () => {
          lkCache.clear();
          localStorage.removeItem('tl.lkcache');
          lkWarmSeen.clear();
          imgSeen.clear();
          toast('缓存已清空');
          renderSettings();
        }));
    setRow(box, '轮询间隔', '面板可见时才跑：消息 20 秒、会话列表 120 秒', div('set-rd', '固定'));
    // 飞书哑掉时最难受的是「看不出为什么」。这个按钮直接把原始错误打在这儿。
    const diag = div('set-rd', '');
    setRow(box, '连接自检', '直接调一次 lark-cli，把原始结果贴在下面',
        btn('mini', '测试连接', async () => {
          diag.textContent = '正在测试…';
          try {
            const r = await call('lark.chats', {}, { silent: true });
            diag.textContent = `OK：拿到 ${(r.chats || []).length} 个会话`
                + (r.has_more ? '（还有更多）' : '');
            diag.style.color = 'var(--ok)';
          } catch (e) {
            diag.textContent = '失败：' + e.message;
            diag.style.color = 'var(--err)';
          }
        }));
    box.appendChild(diag);
  },
  data(box) {
    setHead(box, '数据与存储');
    setRow(box, '池子 + 透镜', '原子落盘（tmp + rename）', div('set-mono', 'taglens_data.json'));
    setRow(box, '截图 / 飞书图片', '粘贴的图和消息里的图都在这儿',
        div('set-mono', 'assets/ · assets/lark/'));
    setRow(box, '本机偏好', '主题、侧栏宽度、快捷键、折叠状态、飞书缓存',
        btn('mini danger', '清空本机偏好', async () => {
          const yes = await askYes('清空这台机器上的界面偏好？',
              '只清浏览器本地存的偏好（主题/快捷键/缓存等），池子里的数据不动。');
          if (!yes) return;
          Object.keys(localStorage).filter(k => k.startsWith('tl.'))
              .forEach(k => localStorage.removeItem(k));
          location.reload();
        }));
  },
  about(box) {
    setHead(box, '关于');
    setRow(box, 'taglens', '一个池子，透镜是过滤器', div('set-mono', 'v2.15'));
    setRow(box, '宿主', shellHost() ? 'WebView2 原生壳（选中链接直接在中间开网页）'
                                    : '普通浏览器（受内嵌限制的站点走分屏弹窗）',
        div('set-mono', location.origin));
    setRow(box, '池子规模', '', div('set-mono',
        state ? `${state.items.length} 条目 · ${state.edges.length} 边 · ${(state.lenses || []).length} 个过滤器` : '—'));
  },
};

// ================================================================ 快捷键
// 一套可重绑的全局快捷键：注册表给默认值，用户的改动存 localStorage。
// 一个中央 keydown 分派器把事件规范化成 "Ctrl+Shift+K" 再查表——**输入框里
// 一律不触发**（除了 Escape，那条另有链路）。另有两个「修饰键型」绑定
// （连线 / 折叠），它们不是和弦，单独在图里判 ev.altKey 之类，见 LINK_KEYS。

const KEYMAP = [
  { id: 'settings', group: '通用', name: '打开设置', def: 'Ctrl+,' },
  { id: 'search', group: '通用', name: '打开搜索', def: 'Ctrl+K' },
  { id: 'navBack', group: '通用', name: '后退（回上一个选中的）', def: 'Alt+ArrowLeft' },
  { id: 'navFwd', group: '通用', name: '前进', def: 'Alt+ArrowRight' },
  { id: 'newItem', group: '通用', name: '新建条目', def: 'Alt+N' },
  { id: 'newLens', group: '通用', name: '新建过滤器', def: 'Alt+F' },
  { id: 'sidebar', group: '通用', name: '折叠 / 展开侧栏', def: 'Ctrl+B' },
  { id: 'theme', group: '通用', name: '切换深浅色', def: 'Alt+T' },
  { id: 'help', group: '通用', name: '打开「这是什么」', def: 'F1' },
  { id: 'viewFlat', group: '视图', name: '切到「文件夹」', def: 'Alt+1' },
  { id: 'openFolder', group: '通用', name: '打开文件夹…', def: 'Ctrl+Shift+O' },
  { id: 'terminal', group: '通用', name: '在工作区开终端', def: 'Ctrl+`' },
  { id: 'viewTree', group: '视图', name: '切到「标签」', def: 'Alt+2' },
  { id: 'viewDag', group: '视图', name: '切到「链路图」', def: 'Alt+3' },
  { id: 'lark', group: '视图', name: '打开小飞书面板', def: 'Alt+L' },
  { id: 'graphFit', group: '链路图', name: '适应视图', def: 'Alt+0' },
  { id: 'graphAll', group: '链路图', name: '返回全部（退出聚焦）', def: 'Alt+Backspace' },
  { id: 'graphExpand', group: '链路图', name: '展开所有折叠的标签', def: 'Alt+E' },
];

let keyBinds = {};

function loadKeys() {
  keyBinds = {};
  KEYMAP.forEach(k => (keyBinds[k.id] = k.def));
  try {
    const saved = JSON.parse(localStorage.getItem('tl.keys') || '{}');
    Object.keys(saved).forEach(id => {
      if (KEYMAP.some(k => k.id === id)) keyBinds[id] = saved[id];
    });
  } catch (e) { /* 存坏了就用默认的 */ }
}

function saveKeys() {
  const diff = {};
  KEYMAP.forEach(k => {
    if (keyBinds[k.id] !== k.def) diff[k.id] = keyBinds[k.id];
  });
  localStorage.setItem('tl.keys', JSON.stringify(diff));
}

// 事件 → "Ctrl+Shift+K" 这种规范串（修饰键顺序固定，便于比对）
function comboOf(ev) {
  const k = ev.key;
  if (['Control', 'Alt', 'Shift', 'Meta'].includes(k)) return '';
  let out = '';
  if (ev.ctrlKey) out += 'Ctrl+';
  if (ev.altKey) out += 'Alt+';
  if (ev.shiftKey) out += 'Shift+';
  let name = k.length === 1 ? k.toUpperCase() : k;
  if (name === ' ') name = 'Space';
  return out + name;
}

const KEY_ACTIONS = {
  settings: () => openSettings(),
  search: () => openSearch(),
  navBack: () => navGo(-1),
  navFwd: () => navGo(1),
  newItem: () => openAdd(),
  newLens: () => newLens(),
  openFolder: () => pickWorkspace(),
  terminal: () => openTerminal(),
  sidebar: () => $('#btnSide').click(),
  theme: () => toggleTheme(),
  help: () => ($('#help').hidden = false),
  viewFlat: () => switchView('fs'),
  viewTree: () => switchView('tree'),
  viewDag: () => switchView('dag'),
  lark: () => $('#actLark').click(),
  graphFit: () => {
    if (ui.view !== 'dag' || !GG) return;
    GG.camT = 0;
    fit();
  },
  graphAll: () => graphUnfocus(),
  graphExpand: () => {
    loadFold();
    if (!ui.gfold.size) return;
    ui.gfold.clear();
    saveFold();
    renderGraph();
    gHeat(.45);
  },
};

function handleKey(ev) {
  if (ev.key === 'Escape') return false;          // ESC 有自己的一条链
  const tgt = ev.target;
  if (tgt && tgt.closest && tgt.closest('input, textarea, select')) return false;
  if (!$('#settings').hidden && ev.key !== 'Escape') return false;   // 录制中别抢
  const combo = comboOf(ev);
  if (!combo) return false;
  const hit = KEYMAP.find(k => keyBinds[k.id] === combo);
  if (!hit || !KEY_ACTIONS[hit.id]) return false;
  ev.preventDefault();
  KEY_ACTIONS[hit.id]();
  return true;
}

// ================================================================ 小飞书
// 实时同步的飞书面板：左会话列表（chat-list 按活跃降序、含单聊；滚到底翻页、
// ↻ 手动刷新、120s 自动合并），右消息流（lark.chatmsgs：向上滚加载历史、
// 20s 轮询按 id 合并新消息）+ 发送（lark.send）。单条消息 / 会话都能
// 「收进池子」（item.addmany ext 幂等）。防泄密群 API 拒读给人话降级卡。
// 轮询只在面板可见时跑（showView 切走即停）。

const lk = {
  chats: [], q: '', chatsTok: '', chatsMore: false,
  cur: null, curName: '', curRef: '',
  msgs: [], msgsTok: '', msgsMore: false, err: '',
  busyC: false, busyM: false, busyOld: false, tM: 0, tC: 0,
  hit: '', hitAt: 0, forItem: '',   // 定位态：要高亮的消息 id / 是否已滚过去 / 由哪个池子条目触发
};

// —— 消息缓存 + 可视区预取 ——
// 切会话先出缓存（连同历史翻页游标一起恢复）再后台刷新；会话列表里看得见的
// 行由 IntersectionObserver 喂进预取泵（1 并发、60s 内不重拉、防泄密群
// 10 分钟退避）。LRU 上限 20 个会话。
const lkCache = new Map();   // chat_id -> { msgs, tok, more, t, err, pin }
const LK_CACHE_MAX = 40;
const lkPfSeen = new Set();
let lkPfObs = null;
let lkPfBusy = false;

function lkCachePut(id, entry) {
  const was = lkCache.get(id);
  if (was) lkCache.delete(id);               // 触摸即移到队尾（Map 保序当 LRU）
  lkCache.set(id, { t: Date.now(), err: false, pin: !!(was && was.pin), ...entry });
  // 池子里有条目指着的会话是**常驻**的（pin），永远不淘汰——不然用户一点
  // 池子里的飞书条目又得重新拉一遍，「瞬间跳转」就没了
  while (lkCache.size > LK_CACHE_MAX) {
    const victim = [...lkCache.keys()].find(k => !lkCache.get(k).pin);
    if (!victim) break;
    lkCache.delete(victim);
  }
  lkPersistSoon();
}

function lkFresh(c) {
  return c && Date.now() - c.t < (c.err ? 600000 : 60000);
}

// ---- 跨刷新的持久化 ----
// 池子条目指着的那几个会话连消息一起落 localStorage：reload 后先上屏再后台
// 刷新（stale-while-revalidate），跳转还是"瞬间"的。整体封顶，超了就不存。
const LK_STORE_KEY = 'tl.lkcache';
const LK_STORE_MAX = 1400000;   // ~1.4MB，localStorage 通常给 5MB
let lkPersistT = 0;

function lkPersistSoon() {
  clearTimeout(lkPersistT);
  lkPersistT = setTimeout(lkPersist, 1500);
}

function lkPersist() {
  try {
    const out = {};
    for (const [id, c] of lkCache) {
      if (!c.pin || c.err || !c.msgs || !c.msgs.length) continue;
      out[id] = { msgs: c.msgs.slice(-120), tok: c.tok, more: c.more, t: c.t };
    }
    const s = JSON.stringify(out);
    if (s.length > LK_STORE_MAX) {           // 太大就只留最近的几个
      const ids = Object.keys(out).slice(-4);
      const trimmed = {};
      ids.forEach(k => (trimmed[k] = out[k]));
      localStorage.setItem(LK_STORE_KEY, JSON.stringify(trimmed));
    } else {
      localStorage.setItem(LK_STORE_KEY, s);
    }
  } catch (e) { /* 配额满就算了，缓存只是加速 */ }
}

function lkRestore() {
  try {
    const raw = localStorage.getItem(LK_STORE_KEY);
    if (!raw) return;
    const o = JSON.parse(raw);
    Object.keys(o).forEach(id => {
      const c = o[id];
      if (c && Array.isArray(c.msgs)) lkCache.set(id, { ...c, err: false, pin: true });
    });
  } catch (e) {
    localStorage.removeItem(LK_STORE_KEY);
  }
}

function lkPfPump() {
  if (lkPfBusy || $('#viewLark').hidden) return;
  const next = [...lkPfSeen].find(id => id !== lk.cur && !lkFresh(lkCache.get(id)));
  if (next == null) return;
  lkPfBusy = true;
  call('lark.chatmsgs', { chat: next }, { silent: true })
      .then(r => lkCachePut(next, {
        msgs: (r.msgs || []).slice().reverse(),
        tok: r.page_token || '',
        more: !!r.has_more,
      }))
      .catch(() => lkCachePut(next, { msgs: [], tok: '', more: false, err: true }))
      .finally(() => {
        lkPfBusy = false;
        setTimeout(lkPfPump, 400);
      });
}

// ---- 池子里飞书条目的预热 ----
// 用户要的是「点池子里的飞书条目，瞬间就跳过去」。冷路径是
// resolveChatId → lark.chatmsgs → 往上翻好几页找那条消息（实测 ~1.5s 起步，
// 消息靠后时更久）。所以每次 refresh 后就把这些会话**提前**拉好放进常驻缓存；
// 消息条目连「翻到那一页」一起预热，跳过去时消息已经在数组里了。
// 串行 1 并发、按 lkFresh 去重，不跟用户的操作抢带宽。
const lkWarmQ = [];
const lkWarmSeen = new Set();
let lkWarmBusy = false;

function prewarmLark() {
  if (!state) return;
  state.items.forEach(n => {
    if (n.kind !== 'lark-chat' && n.kind !== 'lark-msg') return;
    const meta = n.meta || {};
    const isMsg = n.kind === 'lark-msg';
    const cid = isMsg ? (meta.chatId || '')
                      : String(n.ext || '').replace(/^lark-chat:/, '');
    const mid = isMsg ? String(n.ext || '').replace(/^lark-msg:/, '') : '';
    const key = n.id + ':' + cid;
    if (lkWarmSeen.has(key)) return;
    lkWarmSeen.add(key);
    // 没有 chatId 的老条目要按名字反查一次，反查也放进队列里慢慢做
    lkWarmQ.push({ cid, mid, name: isMsg ? (meta.chat || '') : n.label });
  });
  lkWarmPump();
}

async function lkWarmPump() {
  if (lkWarmBusy) return;
  const job = lkWarmQ.shift();
  if (!job) return;
  lkWarmBusy = true;
  try {
    let cid = job.cid;
    if (!cid && job.name) cid = await resolveChatId(job.name);
    if (cid) {
      const c = lkCache.get(cid);
      if (c) c.pin = true;                    // 池子指着它 = 常驻，不参与淘汰
      if (!lkFresh(c)) {
        const r = await call('lark.chatmsgs', { chat: cid }, { silent: true });
        lkCachePut(cid, {
          msgs: (r.msgs || []).slice().reverse(),
          tok: r.page_token || '',
          more: !!r.has_more,
          pin: true,
        });
      }
      // 消息条目：把历史往上翻到那条为止，跳过去就不用等翻页了
      if (job.mid) await warmHunt(cid, job.mid);
    }
  } catch (e) { /* 预热失败静默：用户真点进去时还有冷路径兜底 */
  } finally {
    lkWarmBusy = false;
    if (lkWarmQ.length) setTimeout(lkWarmPump, 300);
  }
}

// 后台把某个会话的历史翻到含 mid 的那一页（最多 8 页，和 huntMsg 一致），
// 结果连游标一起写回缓存。不碰 lk.* 当前视图状态。
async function warmHunt(cid, mid) {
  for (let i = 0; i < 8; i++) {
    const c = lkCache.get(cid);
    if (!c || c.err) return;
    if (c.msgs.some(m => m.id === mid)) return;   // 已经在缓存里了
    if (!c.more || !c.tok) return;
    const r = await call('lark.chatmsgs', { chat: cid, page_token: c.tok },
                         { silent: true });
    const older = (r.msgs || []).slice().reverse();
    lkCachePut(cid, {
      msgs: [...older, ...c.msgs],
      tok: r.page_token || '',
      more: !!r.has_more,
      pin: true,
    });
  }
}

function stopLarkPoll() {
  if (lk.tM) clearInterval(lk.tM);
  if (lk.tC) clearInterval(lk.tC);
  lk.tM = lk.tC = 0;
}

function startLarkPoll() {
  if (lk.tM) return;
  lk.tM = setInterval(() => {
    if (!$('#viewLark').hidden && lk.cur) loadLarkMsgs();
  }, 20000);
  lk.tC = setInterval(() => {
    if (!$('#viewLark').hidden && !lk.q) loadLarkChats(false);   // 定时合并第一页
  }, 120000);
}

function renderLark() {
  if (!lk.chats.length && !lk.busyC) loadLarkChats(true);
  renderLarkChats();
  renderLarkMsgs();
  startLarkPoll();
}

// reset=true 整表重来（首次/搜索/↻）；false = 拉第一页按 id 合并（定时同步：
// 名字就地更新、没见过的会话插到顶部，翻页游标和尾巴不动）
async function loadLarkChats(reset) {
  if (lk.busyC) return;
  lk.busyC = true;
  const q = lk.q;
  try {
    const r = await call('lark.chats', { query: q }, { silent: true });
    if (q !== lk.q) return;   // 输入又变了，丢弃过期结果
    const page = r.chats || [];
    if (reset || !lk.chats.length) {
      lk.chats = page;
      lk.chatsTok = r.page_token || '';
      lk.chatsMore = !!r.has_more;
    } else {
      const known = new Map(lk.chats.map(c => [c.id, c]));
      const fresh = [];
      page.forEach(c => {
        const old = known.get(c.id);
        if (old) Object.assign(old, c);
        else fresh.push(c);
      });
      lk.chats = [...fresh, ...lk.chats];
    }
  } catch (e) {
    toast('拉会话失败：' + e.message, true);
  } finally {
    lk.busyC = false;
  }
  if (!$('#viewLark').hidden) renderLarkChats();
}

// 滚到底翻下一页（追加去重）
async function loadMoreChats() {
  if (lk.busyC || !lk.chatsMore || !lk.chatsTok) return;
  lk.busyC = true;
  try {
    const r = await call('lark.chats', { query: lk.q, page_token: lk.chatsTok },
                         { silent: true });
    const seen = new Set(lk.chats.map(c => c.id));
    (r.chats || []).forEach(c => {
      if (!seen.has(c.id)) lk.chats.push(c);
    });
    lk.chatsTok = r.page_token || '';
    lk.chatsMore = !!r.has_more;
  } catch (e) { /* 滚动翻页失败静默，下次滚动再试 */
  } finally {
    lk.busyC = false;
  }
  if (!$('#viewLark').hidden) renderLarkChats();
}

function larkChatMenu(c, x, y) {
  openMenu(x, y, [
    { label: '收进池子', fn: () => pinLarkChat(c) },
    { label: '在飞书打开', fn: () => call('sys.open', { url: c.ref }).catch(() => {}) },
    '-',
    { label: '刷新此会话', fn: () => {
        lkCache.delete(c.id);
        if (lk.cur === c.id) loadLarkMsgs();
        else selectLarkChat(c);
      } },
  ]);
}

function renderLarkChats() {
  const box = $('#larkChats');
  const keepTop = box.scrollTop;
  box.innerHTML = '';
  if (!lk.chats.length) {
    const d = div('hint', lk.busyC ? '正在拉会话…' : '没有会话');
    d.style.padding = '10px';
    box.appendChild(d);
    return;
  }
  if (lkPfObs) lkPfObs.disconnect();
  lkPfSeen.clear();
  lkPfObs = new IntersectionObserver(es => {
    es.forEach(e => {
      const id = e.target.dataset.cid;
      if (e.isIntersecting) lkPfSeen.add(id);
      else lkPfSeen.delete(id);
    });
    lkPfPump();   // 看到哪里就预取哪里
  }, { root: box });
  lk.chats.forEach(c => {
    const row = div('lchat' + (c.id === lk.cur ? ' on' : ''));
    row.dataset.cid = c.id;
    row.appendChild(ring(''));
    const nm = div('nm', c.name);
    row.appendChild(nm);
    row.title = c.name + (c.desc ? '\n' + c.desc : '');
    row.addEventListener('click', () => {
      lk.forItem = '';   // 手点会话 = 自己在翻，解除条目定位态
      selectLarkChat(c);
    });
    row.addEventListener('contextmenu', ev => {
      ev.preventDefault();
      larkChatMenu(c, ev.clientX, ev.clientY);
    });
    box.appendChild(row);
    lkPfObs.observe(row);
  });
  if (lk.chatsMore) {
    const more = div('hint', lk.busyC ? '正在加载更多…' : '下滑加载更多');
    more.style.cssText = 'text-align:center;padding:6px 0 10px;font-size:11px';
    box.appendChild(more);
  }
  box.scrollTop = keepTop;
}

// hitMsg 给「从池子里的飞书消息条目跳过来」用：那条消息会被高亮并滚到视野中央
function selectLarkChat(c, hitMsg) {
  // 换会话给个入场 tween：缓存命中时消息是"啪"地整块换掉的，没有过渡会很硬。
  // 重播动画要先摘 class 再强制回流，否则同一个 class 不会重新触发。
  const box = $('#larkMsgs');
  if (box && !RM && lk.cur !== c.id) {
    box.classList.remove('lswap');
    void box.offsetWidth;
    box.classList.add('lswap');
  }
  lk.cur = c.id;
  lk.curName = c.name;
  lk.curRef = c.ref;
  lk.hit = hitMsg || '';
  lk.hitAt = 0;
  const hit = lkCache.get(c.id);
  if (hit && !hit.err) {   // 缓存先上屏（连历史游标一起恢复），后台再刷新
    lk.msgs = hit.msgs;
    lk.msgsTok = hit.tok || '';
    lk.msgsMore = !!hit.more;
  } else {
    lk.msgs = [];
    lk.msgsTok = '';
    lk.msgsMore = false;
  }
  lk.err = '';
  $('#larkChatName').textContent = c.name;
  $('#larkChatName').classList.remove('hint');
  $('#larkInput').disabled = false;
  $('#larkSend').disabled = false;
  $('#larkPin').hidden = false;
  $('#larkOpenChat').hidden = false;
  renderLarkChats();
  renderLarkMsgs(true);
  return loadLarkMsgs();   // 返回 promise：定位流程要等它才知道消息在不在这一页
}

// 拉最新一页并按 id 合并进已加载的历史（不清历史、不动向上翻页的游标）
async function loadLarkMsgs() {
  if (!lk.cur || lk.busyM) return;
  lk.busyM = true;
  const cur = lk.cur;
  try {
    const r = await call('lark.chatmsgs', { chat: cur }, { silent: true });
    const latest = (r.msgs || []).slice().reverse();   // 旧→新
    if (lk.cur !== cur) {   // 用户已切走：只填缓存
      lkCachePut(cur, { msgs: latest, tok: r.page_token || '', more: !!r.has_more });
      return;
    }
    if (!lk.msgs.length) {
      lk.msgs = latest;
      lk.msgsTok = r.page_token || '';
      lk.msgsMore = !!r.has_more;
    } else {
      const seen = new Set(lk.msgs.map(m => m.id));
      latest.forEach(m => {
        if (!seen.has(m.id)) lk.msgs.push(m);   // 新消息追加到底
      });
    }
    lk.err = '';
    lkCachePut(cur, { msgs: lk.msgs, tok: lk.msgsTok, more: lk.msgsMore });
  } catch (e) {
    lkCachePut(cur, { msgs: [], tok: '', more: false, err: true });
    if (lk.cur === cur) {
      lk.err = e.message;
      lk.msgs = [];
    }
  } finally {
    lk.busyM = false;
  }
  if (!$('#viewLark').hidden) renderLarkMsgs();
}

// 向上滚到顶：加载更旧一页，前插并保持视口位置
async function loadOlderMsgs() {
  if (!lk.cur || lk.busyOld || !lk.msgsMore || !lk.msgsTok) return;
  lk.busyOld = true;
  const cur = lk.cur;
  const box = $('#larkMsgs');
  try {
    const r = await call('lark.chatmsgs', { chat: cur, page_token: lk.msgsTok },
                         { silent: true });
    if (lk.cur !== cur) return;
    const older = (r.msgs || []).slice().reverse();
    const seen = new Set(lk.msgs.map(m => m.id));
    lk.msgs = [...older.filter(m => !seen.has(m.id)), ...lk.msgs];
    lk.msgsTok = r.page_token || '';
    lk.msgsMore = !!r.has_more;
    lkCachePut(cur, { msgs: lk.msgs, tok: lk.msgsTok, more: lk.msgsMore });
    const oldH = box.scrollHeight, oldTop = box.scrollTop;
    const hadHit = lk.hitAt;
    renderLarkMsgs();
    // 正好翻出目标消息的那一次别钉视口：那次渲染已经把它滚到中间了，钉回去就白找了
    if (!(lk.hit && !hadHit && lk.hitAt)) box.scrollTop = box.scrollHeight - oldH + oldTop;
  } catch (e) { /* 顶部翻页失败静默，再滚再试 */
  } finally {
    lk.busyOld = false;
  }
}

const escH = s => s.replace(/[&<>"]/g,
    ch => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[ch]));

const shortUrl = u => (u.length > 56 ? u.slice(0, 56) + '…' : u);

// 从 i 处的 open 括号找配对的 close（**数深度**，支持嵌套）；找不到回 -1。
function matchBracket(s, i, open, close) {
  let d = 0;
  for (let j = i; j < s.length; j++) {
    if (s[j] === open) d++;
    else if (s[j] === close && --d === 0) return j;
  }
  return -1;
}

// 资源 key（服务端把图片/文件的 key 原样留在 ![](…) / [](…) 里）
const RES_KEY = /^(img|file)_[A-Za-z0-9_.-]+$/;

// 行内标记扫描器。**为什么不用正则**：飞书的链接文字里经常自带方括号，
// 比如「任务指南」那条的 `[Feature[#1]: …](https://…)`——`\[([^\]]+)\]` 在
// 第一个 `]` 就断了，整条链接渲染失败（用户报的「链接渲染失败」的真身）。
// 这里自己数括号深度，嵌套多少层都吃得下。
// 输入是**已经转义过**的串（安全底线：先转义再上标记），所以片段直接拼。
// depth>0 = 正在渲染链接文字，里面不再认链接（免得套出嵌套 <a>）。
function inlineLark(s, msg, depth = 0) {
  let out = '';
  let i = 0;
  while (i < s.length) {
    const c = s[i];

    // 图片 ![alt](img_key | url)
    if (c === '!' && s[i + 1] === '[') {
      const rb = matchBracket(s, i + 1, '[', ']');
      if (rb > 0 && s[rb + 1] === '(') {
        const rp = matchBracket(s, rb + 1, '(', ')');
        if (rp > 0) {
          out += imgHtml(s.slice(i + 2, rb), s.slice(rb + 2, rp), msg);
          i = rp + 1;
          continue;
        }
      }
    }

    // 链接 / 文件 [文字](url | file_key)
    if (c === '[') {
      const rb = matchBracket(s, i, '[', ']');
      if (rb > 0 && s[rb + 1] === '(') {
        const rp = matchBracket(s, rb + 1, '(', ')');
        if (rp > 0) {
          const txt = s.slice(i + 1, rb);
          const tgt = s.slice(rb + 2, rp);
          if (RES_KEY.test(tgt)) {
            out += fileHtml(txt, tgt, msg);
            i = rp + 1;
            continue;
          }
          if (!depth && /^https?:\/\//i.test(tgt)) {
            // 文字本身就是这条 url（卡片里很常见）就显示缩短版，别刷屏
            const label = txt && txt !== tgt ? inlineLark(txt, msg, depth + 1)
                                             : shortUrl(tgt);
            out += `<a href="#" data-url="${tgt}">${label}</a>`;
            i = rp + 1;
            continue;
          }
        }
      }
      // 分享出来的**群名片** `[Chat card: oc_…]`：别把 oc_ 原样糊在屏幕上，
      // 换成群名 chip（名字从已加载的会话列表反查），点一下就切过去。
      const cc = /^\[Chat card:\s*(oc_[A-Za-z0-9]+)\]/.exec(s.slice(i));
      if (cc) {
        const known = lk.chats.find(x => x.id === cc[1]);
        out += `<span class="lchip lchat-card" data-chat="${cc[1]}">👥 ` +
               `${known ? escH(known.name) : '群名片'}</span>`;
        i += cc[0].length;
        continue;
      }
      // 不成链接的短方括号 = 飞书表情/占位（[冷汗] [图片] [文件]）。
      // 链接文字里不认——Gerrit 标题里的 [#1] 是正文，不该被当表情灰掉。
      if (!depth && rb > 0 && rb - i <= 8 && !/[\s<&]/.test(s.slice(i + 1, rb))) {
        out += `<span class="lemo">${s.slice(i, rb + 1)}</span>`;
        i = rb + 1;
        continue;
      }
    }

    // @提及：把 open_id 吞掉，只留名字
    if (c === '@') {
      const m = /^@([^\s(（@]{1,24})(?:\((o[nuc]_[A-Za-z0-9]+)\))?/.exec(s.slice(i));
      if (m && (m[2] || m[1])) {
        out += `<span class="lat">@${m[1]}</span>`;
        i += m[0].length;
        continue;
      }
    }

    // 裸 url
    if (!depth && (s.startsWith('http://', i) || s.startsWith('https://', i))) {
      let j = i;
      while (j < s.length && !/[\s<)）]/.test(s[j])) j++;
      let u = s.slice(i, j);
      while (/[.,;:！。，、]$/.test(u)) u = u.slice(0, -1);   // 别把句读吃进链接
      if (u.length > 10) {
        out += `<a href="#" data-url="${u}">${shortUrl(u)}</a>`;
        i += u.length;
        continue;
      }
    }

    // `行内代码`
    if (c === '`') {
      const e = s.indexOf('`', i + 1);
      if (e > i && e - i <= 200) {
        out += `<code>${s.slice(i + 1, e)}</code>`;
        i = e + 1;
        continue;
      }
    }

    // **粗体**
    if (c === '*' && s[i + 1] === '*') {
      const e = s.indexOf('**', i + 2);
      if (e > i && e - i <= 300) {
        out += `<b>${inlineLark(s.slice(i + 2, e), msg, depth + 1)}</b>`;
        i = e + 2;
        continue;
      }
    }

    out += c;
    i++;
  }
  return out;
}

// 迷你 markdown（无依赖、**先转义再上标记**，安全）：标题/列表/引用/分隔线
// 按行，行内交给 inlineLark。链接点击统一走 sys.open。
function mdLark(t, msg) {
  return escH(t || '').split('\n').map(line => {
    let l = line;
    let cls = '';
    if (/^\s*(-{3,}|\*{3,}|_{3,})\s*$/.test(l)) return '<span class="md-hr"></span>';
    if (/^#{1,4}\s+/.test(l)) {
      l = l.replace(/^#{1,4}\s+/, '');
      cls = 'md-h';
    } else if (/^\s*[-•*·]\s+/.test(l) && !/^\s*\*\*/.test(l)) {
      l = l.replace(/^\s*[-•*·]\s+/, '');
      cls = 'md-li';
    } else if (/^&gt;\s?/.test(l)) {
      l = l.replace(/^&gt;\s?/, '');
      cls = 'md-q';
    }
    l = inlineLark(l, msg);
    return cls ? `<span class="${cls}">${l}</span>` : l;
  }).join('\n');
}

// ================================================================ 飞书文档正文
// 为什么有这一套：wiki/docx 在预览里要过**设备可信**那道墙，而预览的
// WebView2 profile 是独立 profile，在飞书眼里永远是一台没绑定过的新设备，
// 于是每次都停在「立即授权」上——那是机器级安全策略，页面里绕不过去。
// 但同一份正文用**用户身份的 API** 取是完全合法的（用户本来就有权限），
// 所以正文我们自己取回来自己渲染。服务端 op：lark.doc。
//
// CLI 的 markdown 导出会残留一批 DocxXML 片段（表格 / 高亮块 / 附件 /
// 多栏 / 文档引用 / 群名片）——那些片段这里过一遍**白名单消毒器**再上屏，
// 绝不把远端 HTML 原样塞进 innerHTML。

const LARK_DOC_RE = /^https?:\/\/[^/]*\b(?:feishu\.cn|larksuite\.com)\/(wiki|docx|docs|doc)\//i;

// 这条 ref 是不是一篇能读正文的飞书文档
function larkDocRef(n) {
  return n && n.ref && LARK_DOC_RE.test(n.ref) ? n.ref : '';
}

const docOrigin = url => { try { return new URL(url).origin; } catch { return ''; } };

// ---- DocxXML 片段 -> 我们自己的安全 DOM ----
// 只留白名单里的标签，属性一律不抄（要用的自己重建），所以脚本/事件/
// javascript: 这些从源头就进不来。
const DOC_KEEP = {
  P: 'p', B: 'strong', STRONG: 'strong', I: 'em', EM: 'em', U: 'u', S: 's', DEL: 's',
  CODE: 'code', BR: 'br', UL: 'ul', OL: 'ol', LI: 'li', TABLE: 'table', THEAD: 'thead',
  TBODY: 'tbody', TR: 'tr', TD: 'td', TH: 'th', BLOCKQUOTE: 'blockquote',
  H1: 'h3', H2: 'h3', H3: 'h4', H4: 'h5', H5: 'h6', H6: 'h6', DIV: 'div', SPAN: 'span',
};
const DOC_DROP = new Set(['COLGROUP', 'COL', 'SCRIPT', 'STYLE', 'IFRAME', 'OBJECT', 'EMBED']);

const fmtBytes = n => {
  const v = Number(n);
  if (!Number.isFinite(v) || v <= 0) return '';
  const u = ['B', 'KB', 'MB', 'GB'];
  let i = 0, x = v;
  while (x >= 1024 && i < u.length - 1) { x /= 1024; i++; }
  return (x < 10 && i ? x.toFixed(1) : Math.round(x)) + ' ' + u[i];
};

function docChip(cls, icon, text, url) {
  const el = document.createElement(url ? 'a' : 'span');
  el.className = cls;
  if (url) {
    el.href = '#';
    el.dataset.url = url;
  }
  el.append(icon + ' ' + text);
  return el;
}

// <source name href mime size> —— 附件。图片就直接铺开，别的给一枚可点的文件条。
function docSource(el, origin) {
  const href = el.getAttribute('href') || '';
  const name = el.getAttribute('name') || '附件';
  const mime = el.getAttribute('mime') || '';
  const size = fmtBytes(el.getAttribute('size'));
  const web = /^https:\/\//i.test(href);
  if (web && (/^image\//i.test(mime) || /\.(png|jpe?g|gif|webp|bmp|svg)$/i.test(name))) {
    const im = document.createElement('img');
    im.className = 'doc-img';
    im.loading = 'lazy';
    im.src = href;
    im.alt = name;
    return im;
  }
  return docChip('doc-file', '📎', name + (size ? ' · ' + size : ''), web ? href : '');
}

function docXml(node, origin, out) {
  node.childNodes.forEach(ch => {
    if (ch.nodeType === 3) {   // 文本
      if (ch.nodeValue) out.append(ch.nodeValue);
      return;
    }
    if (ch.nodeType !== 1) return;
    const tag = ch.tagName.toUpperCase();
    if (DOC_DROP.has(tag)) return;

    if (tag === 'CALLOUT') {
      const box = document.createElement('div');
      box.className = 'doc-callout';
      const emo = ch.getAttribute('emoji');
      if (emo) {
        const e = document.createElement('span');
        e.className = 'doc-cal-emoji';
        e.append(emo);
        box.append(e);
      }
      const body = document.createElement('div');
      body.className = 'doc-cal-body';
      docXml(ch, origin, body);
      box.append(body);
      out.append(box);
      return;
    }
    if (tag === 'CITE') {
      const id = ch.getAttribute('doc-id') || '';
      const kind = (ch.getAttribute('file-type') || 'wiki').toLowerCase();
      const title = ch.getAttribute('title') || '文档';
      out.append(docChip('doc-chip', '📄', title,
          id && origin ? `${origin}/${kind === 'wiki' ? 'wiki' : 'docx'}/${id}` : ''));
      return;
    }
    if (tag === 'CHAT_CARD') {
      const cid = ch.getAttribute('chat-id') || '';
      out.append(docChip('doc-chip', '💬', ch.getAttribute('name') || '群聊',
          cid ? `https://applink.feishu.cn/client/chat/open?openChatId=${cid}` : ''));
      return;
    }
    if (tag === 'SOURCE') {
      out.append(docSource(ch, origin));
      return;
    }
    if (tag === 'FIGURE' || tag === 'GRID' || tag === 'COLUMN') {
      const box = document.createElement('div');
      box.className = tag === 'GRID' ? 'doc-grid' : tag === 'COLUMN' ? 'doc-col' : 'doc-fig';
      docXml(ch, origin, box);
      out.append(box);
      return;
    }
    const keep = DOC_KEEP[tag];
    if (!keep) {                       // 不认识的壳：脱掉，内容留着
      docXml(ch, origin, out);
      return;
    }
    const el = document.createElement(keep);
    docXml(ch, origin, el);
    out.append(el);
  });
}

function docXmlBlock(html, origin) {
  const box = document.createElement('div');
  box.className = 'doc-xml';
  const dom = new DOMParser().parseFromString(html, 'text/html');
  docXml(dom.body, origin, box);
  return box;
}

// ---- 行内 ----
// 先整段转义再上标记，所以正文里的 < > 永远只是字面量。链接/图片先换成
// 占位符，免得后面的裸链接正则把 data-url 里的地址再链一遍。
function docInline(s, origin) {
  const slots = [];
  const hold = html => { slots.push(html); return `\u0000${slots.length - 1}\u0000`; };
  let out = '';
  let i = 0;
  const src = String(s);
  while (i < src.length) {
    const c = src[i];
    if (c === '!' && src[i + 1] === '[') {
      const rb = matchBracket(src, i + 1, '[', ']');
      const rp = rb > 0 && src[rb + 1] === '(' ? matchBracket(src, rb + 1, '(', ')') : -1;
      if (rp > 0) {
        const alt = src.slice(i + 2, rb);
        const u = src.slice(rb + 2, rp).trim();
        out += /^https?:\/\//i.test(u)
            ? hold(`<img class="doc-img" loading="lazy" src="${escH(u)}" alt="${escH(alt).slice(0, 300)}" title="${escH(alt).slice(0, 300)}">`)
            : escH(alt);
        i = rp + 1;
        continue;
      }
    }
    if (c === '[') {
      const rb = matchBracket(src, i, '[', ']');
      const rp = rb > 0 && src[rb + 1] === '(' ? matchBracket(src, rb + 1, '(', ')') : -1;
      if (rp > 0) {
        const txt = src.slice(i + 1, rb);
        const u = src.slice(rb + 2, rp).trim();
        if (/^https?:\/\//i.test(u)) {
          out += hold(`<a href="#" data-url="${escH(u)}">${escH(txt || shortUrl(u))}</a>`);
          i = rp + 1;
          continue;
        }
      }
    }
    out += escH(c);
    i++;
  }
  // 裸链接
  out = out.replace(/https?:\/\/[^\s<>"'）」、，]+/g,
      u => hold(`<a href="#" data-url="${u}">${shortUrl(u)}</a>`));
  out = out.replace(/`([^`]+)`/g, (_, x) => `<code>${x}</code>`)
      .replace(/\*\*([^*]+)\*\*/g, (_, x) => `<strong>${x}</strong>`)
      .replace(/(^|[^*])\*([^*]+)\*/g, (_, a, x) => `${a}<em>${x}</em>`)
      .replace(/~~([^~]+)~~/g, (_, x) => `<s>${x}</s>`);
  return out.replace(/\u0000(\d+)\u0000/g, (_, k) => slots[+k]);
}

// ---- 整篇 ----
// 返回一个 DocumentFragment（XML 片段那部分是真 DOM，不走 innerHTML）。
function mdDoc(md, origin) {
  const lines = String(md || '').split('\n');
  const frag = document.createDocumentFragment();
  let html = [];                       // 攒着的纯 markdown 段落
  const flushHtml = () => {
    if (!html.length) return;
    const box = document.createElement('div');
    box.className = 'doc-md';
    box.innerHTML = html.join('');
    frag.append(box);
    html = [];
  };
  let i = 0;
  while (i < lines.length) {
    const raw = lines[i];
    const s = raw.trim();

    if (!s) { i++; continue; }

    // 代码块
    if (s.startsWith('```')) {
      const lang = s.slice(3).trim();
      const body = [];
      i++;
      while (i < lines.length && !lines[i].trim().startsWith('```')) body.push(lines[i++]);
      i++;   // 吃掉收尾的 ```
      html.push(`<pre class="doc-pre"${lang ? ` data-lang="${escH(lang)}"` : ''}>` +
                `<code>${escH(body.join('\n'))}</code></pre>`);
      continue;
    }

    // DocxXML 片段（可能跨行）
    if (s.startsWith('<') && /^<(callout|table|grid|figure|source|cite|chat_card|quote_container|column)\b/i.test(s)) {
      const m = /^<([a-zA-Z_][\w-]*)/.exec(s);
      const tag = m[1];
      const openRe = new RegExp(`<${tag}(\\s[^>]*)?>`, 'gi');
      const selfRe = new RegExp(`<${tag}(\\s[^>]*)?/>`, 'gi');
      const closeRe = new RegExp(`</${tag}\\s*>`, 'gi');
      const buf = [];
      let depth = 0;
      do {
        const l = lines[i];
        buf.push(l);
        depth += (l.match(openRe) || []).length - (l.match(selfRe) || []).length -
                 (l.match(closeRe) || []).length;
        i++;
      } while (depth > 0 && i < lines.length);
      flushHtml();
      frag.append(docXmlBlock(buf.join('\n'), origin));
      continue;
    }

    // 分割线
    if (/^(-{3,}|\*{3,}|_{3,})$/.test(s)) { html.push('<hr>'); i++; continue; }

    // 标题
    const h = /^(#{1,6})\s+(.*)$/.exec(s);
    if (h) {
      const lv = Math.min(h[1].length + 1, 6);   // 文档的 # 是二级，页头才是标题
      html.push(`<h${lv}>${docInline(h[2], origin)}</h${lv}>`);
      i++;
      continue;
    }

    // 引用
    if (s.startsWith('>')) {
      const body = [];
      while (i < lines.length && lines[i].trim().startsWith('>'))
        body.push(lines[i++].trim().replace(/^>\s?/, ''));
      html.push(`<blockquote>${docInline(body.join('\n'), origin)}</blockquote>`);
      continue;
    }

    // 竖线表格
    if (s.startsWith('|') && s.endsWith('|')) {
      const rows = [];
      while (i < lines.length && lines[i].trim().startsWith('|')) rows.push(lines[i++].trim());
      const cells = r => r.replace(/^\||\|$/g, '').split('|').map(x => x.trim());
      const sep = rows[1] && /^[\s|:-]+$/.test(rows[1]);
      const head = sep ? cells(rows[0]) : null;
      const body = rows.slice(sep ? 2 : 0).map(cells);
      html.push('<table>' +
          (head ? `<thead><tr>${head.map(c => `<th>${docInline(c, origin)}</th>`).join('')}</tr></thead>` : '') +
          `<tbody>${body.map(r => `<tr>${r.map(c => `<td>${docInline(c, origin)}</td>`).join('')}</tr>`).join('')}</tbody>` +
          '</table>');
      continue;
    }

    // 列表（连续同类行合成一个 ul/ol）
    const li = /^([-*+]|\d+[.)])\s+(.*)$/.exec(s);
    if (li) {
      const ord = /\d/.test(li[1][0]);
      const items = [];
      while (i < lines.length) {
        const t = lines[i].trim();
        const m2 = /^([-*+]|\d+[.)])\s+(.*)$/.exec(t);
        if (!m2 || /\d/.test(m2[1][0]) !== ord) break;
        items.push(m2[2]);
        i++;
      }
      html.push(`<${ord ? 'ol' : 'ul'}>` +
          items.map(x => `<li>${docInline(x, origin)}</li>`).join('') +
          `</${ord ? 'ol' : 'ul'}>`);
      continue;
    }

    // 普通段落：连着的非空行并成一段
    const para = [];
    while (i < lines.length) {
      const t = lines[i].trim();
      if (!t || t.startsWith('#') || t.startsWith('```') || t.startsWith('>') ||
          t.startsWith('|') || /^([-*+]|\d+[.)])\s/.test(t) ||
          (t.startsWith('<') && /^<[a-zA-Z_]/.test(t))) break;
      para.push(lines[i++]);
    }
    if (para.length) html.push(`<p>${docInline(para.join('\n'), origin)}</p>`);
    else i++;
  }
  flushHtml();
  return frag;
}

// ---- 取正文 + 上屏 ----
// 缓存优先上屏、后台再刷（跟消息面板一个套路）。图片用的是带签名的
// 直链，签名一小时就过期——所以每次打开都后台重取一遍，正文一到就整体换掉。
const DOC_CACHE_KEY = u => 'tl.doc.' + u.replace(/[#?].*$/, '');

function docCacheGet(url) {
  try { return JSON.parse(localStorage.getItem(DOC_CACHE_KEY(url)) || 'null'); }
  catch { return null; }
}

function docCacheSet(url, v) {
  try { localStorage.setItem(DOC_CACHE_KEY(url), JSON.stringify(v)); } catch { /* 满了就算了 */ }
}

function docPaint(n, r, stale) {
  if (ui.focus !== n.id) return;       // 用户已经点别处去了
  const box = $('#docBody');
  box.innerHTML = '';
  const h = div('doc-title');
  h.textContent = r.title || n.label;
  box.appendChild(h);
  const sub = div('doc-sub');
  sub.textContent = (stale ? '缓存的正文，正在刷新…' : '正文由飞书 API 取回（读的是你自己的权限）') +
      ' · ' + urlBrief(n.ref);
  box.appendChild(sub);
  box.appendChild(mdDoc(r.content, docOrigin(n.ref)));
  if (!stale) box.scrollIntoView?.({ block: 'start' });
}

function docFail(n, msg) {
  if (ui.focus !== n.id) return;
  const box = $('#docBody');
  box.innerHTML = '';
  box.appendChild(div('doc-title', n.label));
  const card = div('doc-err');
  card.appendChild(div('', '读不到这篇文档的正文：' + msg));
  const row = div('row');
  row.appendChild(btn('mini', '重试', () => showDoc(n, true)));
  row.appendChild(btn('mini', '开网页版', () => setDocMode('web')));
  row.appendChild(btn('mini', '在浏览器打开',
      () => call('sys.open', { url: n.ref }).catch(e => toast(e.message, true))));
  card.appendChild(row);
  box.appendChild(card);
}

let docBusy = '';

async function showDoc(n, force) {
  shellSync(null);            // 原生预览是系统窗口，不收起来它会盖住正文
  showView('viewDoc');
  const url = n.ref;
  const hit = force ? null : docCacheGet(url);
  if (hit && hit.content) docPaint(n, hit, true);
  else {
    const box = $('#docBody');
    box.innerHTML = '';
    box.appendChild(div('doc-title', n.label));
    box.appendChild(div('doc-sub', '正在取正文…（第一次要几秒）'));
  }
  if (docBusy === url && !force) return;
  docBusy = url;
  try {
    const r = await call('lark.doc', { url }, { silent: true });
    if (!r.content) throw new Error(r.error || '返回是空的');
    docCacheSet(url, { title: r.title, content: r.content, t: Date.now() });
    docPaint(n, r, false);
  } catch (e) {
    if (hit && hit.content) {
      if (ui.focus === n.id) $('.doc-sub') &&
          ($('.doc-sub').textContent = '刷新失败，看到的是缓存：' + e.message);
    } else {
      docFail(n, e.message);
    }
  } finally {
    if (docBusy === url) docBusy = '';
  }
}

function setDocMode(m) {
  ui.docMode = m;
  localStorage.setItem('tl.docmode', m);
  renderInspector();
}

// ---- 设备可信授权的提示条 ----
// 飞书对 L4 文档要求「当前设备已授权」，而壳的预览 profile（.webview2/）在飞书
// 眼里永远是一台新设备，所以第一次会撞墙：文档页弹「禁止预览 → 去处置」→
// security.feishu.cn 挑战页 →「立即授权」→ 一条 lark://…/security/bind_device
// 深链交给客户端。**客户端处理成功是静默的**（challengeType 7 +
// needCertVerify=false，不弹窗不发消息），所以「点了没反应」是正常表现，刷新
// 一下就好了。真正的坑是：客户端跑久了会不再处理深链（连 chat/open 都吞），
// 这时候唯一的解法是重启客户端 —— 见坑 AF。
let pvNoticeTimer = 0;

function pvNotice(kind) {
  const box = $('#pvNotice');
  if (!box) return;
  $('#pvNoticeText').textContent = kind === 'bind_device'
      ? '已把「设备授权」请求交给飞书客户端。客户端**不会弹窗**，成功是静默的——等两三秒点「重新加载」即可。'
          .replace(/\*\*/g, '')
      : '刚打开了一个客户端链接。';
  box.hidden = false;   // 高度一变，#pvHost 的 ResizeObserver 会把新矩形发给壳
  clearTimeout(pvNoticeTimer);
  // 授权一般两三秒就落库了；自动帮用户刷一次，省得他对着旧页面发呆
  pvNoticeTimer = setTimeout(() => {
    if (!box.hidden && shellHost()) shellHost().postMessage({ op: 'preview.reload' });
  }, 4000);
}

function hidePvNotice() {
  const box = $('#pvNotice');
  if (!box || box.hidden) return;
  clearTimeout(pvNoticeTimer);
  box.hidden = true;
}

// ---- 消息里的图片 / 文件 ----
// 服务端把资源 key 留在正文里；前端拿 key 走 lark.resource 下载到
// assets/lark/（磁盘缓存，第二次是纯本地读），拿到 path 就换 src。
// **只拉可见的**（IntersectionObserver 喂队列，串行 1 并发），免得一进群
// 就把几十张图全拽下来。
const imgSeen = new Map();     // file key -> "assets/…" | "ERR"
const imgQueue = [];
let imgBusy = false;
let imgObs = null;

function imgHtml(alt, tgt, msg) {
  if (/^https?:\/\//i.test(tgt)) return `<img class="limg" src="${tgt}" alt="${alt}">`;
  if (!RES_KEY.test(tgt)) return `<span class="lemo">[${alt || '图片'}]</span>`;
  const hit = imgSeen.get(tgt);
  if (hit && hit !== 'ERR') return `<img class="limg" src="/${hit}" alt="${alt}">`;
  const mid = (msg && msg.id) || '';
  const label = hit === 'ERR' ? '图片加载失败 · 点击重试'
              : larkAutoImg() ? '图片加载中…' : '图片 · 点击查看';
  return `<span class="limg-ph" data-key="${tgt}" data-msg="${mid}"` +
         `${hit === 'ERR' ? ' data-err="1"' : ''}>${label}</span>`;
}

function fileHtml(label, tgt, msg) {
  const mid = (msg && msg.id) || '';
  return `<span class="lfile" data-key="${tgt}" data-msg="${mid}" title="点击下载到 assets/lark/">` +
         `📎 ${label || '文件'}</span>`;
}

function imgPump() {
  if (imgBusy) return;
  const job = imgQueue.shift();
  if (!job) return;
  if (imgSeen.has(job.key)) { imgPump(); return; }
  imgBusy = true;
  call('lark.resource', { msg: job.msg, key: job.key, type: 'image' }, { silent: true })
      .then(r => {
        imgSeen.set(job.key, r.path);
        document.querySelectorAll(`.limg-ph[data-key="${CSS.escape(job.key)}"]`)
            .forEach(ph => {
              const im = document.createElement('img');
              im.className = 'limg';
              im.src = '/' + r.path;
              ph.replaceWith(im);
            });
      })
      .catch(() => {
        imgSeen.set(job.key, 'ERR');
        document.querySelectorAll(`.limg-ph[data-key="${CSS.escape(job.key)}"]`)
            .forEach(ph => { ph.textContent = '图片加载失败'; ph.dataset.err = '1'; });
      })
      .finally(() => {
        imgBusy = false;
        setTimeout(imgPump, 60);
      });
}

// 渲染完一批消息后调用。**默认不自动拉图**：占位块点一下才下载
// （群里刷屏的图很多，自动拉既吃带宽又吃磁盘）。设置台里可以打开自动加载，
// 打开后才用 IntersectionObserver 把可见的占位喂进队列。
function larkAutoImg() {
  return localStorage.getItem('tl.autoimg') === '1';
}

function wireLarkImgs(box) {
  if (!larkAutoImg()) return;
  if (!imgObs) {
    imgObs = new IntersectionObserver(es => {
      es.forEach(e => {
        if (!e.isIntersecting) return;
        const el = e.target;
        imgObs.unobserve(el);
        if (!el.dataset.key || !el.dataset.msg || el.dataset.err) return;
        imgQueue.push({ key: el.dataset.key, msg: el.dataset.msg });
        imgPump();
      });
    }, { root: null, rootMargin: '200px' });
  }
  box.querySelectorAll('.limg-ph[data-key]').forEach(el => imgObs.observe(el));
}

// 消息里第一个 http(s) 链接（右键菜单用）
function firstUrlOf(t) {
  const m = (t || '').match(/https?:\/\/[^\s<)\]]+/);
  return m ? m[0] : '';
}

function larkMsgMenu(m, x, y) {
  const u = firstUrlOf(m.text);
  openMenu(x, y, [
    { label: '复制文本', fn: async () => {
        try {
          await navigator.clipboard.writeText(m.text);
          toast('已复制');
        } catch (e) { toast('复制失败', true); }
      } },
    u ? { label: '打开链接', fn: () => call('sys.open', { url: u }).catch(() => {}) } : null,
    u ? { label: '复制链接', fn: async () => {
        try {
          await navigator.clipboard.writeText(u);
          toast('已复制链接');
        } catch (e) { toast('复制失败', true); }
      } } : null,
    '-',
    { label: '收进池子', fn: () => pinLarkMsg(m) },
    m.applink ? { label: '在飞书打开', fn: () => call('sys.open', { url: m.applink }).catch(() => {}) } : null,
  ]);
}

function renderLarkMsgs(jump) {
  const box = $('#larkMsgs');
  const atBottom = jump || box.scrollHeight - box.scrollTop - box.clientHeight < 40;
  box.innerHTML = '';
  if (!lk.cur) {
    const d = div('hint', '左边选一个会话，消息会实时刷新（20 秒一轮）。');
    d.id = 'larkEmpty';
    box.appendChild(d);
    return;
  }
  if (lk.err) {
    const d = div('');
    d.id = 'larkErr';
    const p1 = div('serif', '这个会话读不出来');
    p1.style.fontSize = '15px';
    const p2 = div('hint', lk.err.includes('231203') || lk.err.includes('Restricted')
        ? '群开了防泄密模式，接口不给读历史消息；仍可以直接发消息，或「去飞书」看。'
        : lk.err);
    d.appendChild(p1);
    d.appendChild(p2);
    box.appendChild(d);
    return;
  }
  if (!lk.msgs.length) {
    const d = div('hint', lk.busyM ? '正在拉消息…' : '还没有消息');
    d.id = 'larkEmpty';
    box.appendChild(d);
    return;
  }
  if (lk.msgsMore) {
    const top = div('hint', lk.busyOld ? '正在加载历史…' : '↑ 向上滚动加载历史');
    top.style.cssText = 'text-align:center;font-size:11px;flex:none';
    box.appendChild(top);
  }
  lk.msgs.forEach(m => {
    const row = div('lmsg' + (m.stype === 'app' ? ' bot' : '') +
        (lk.hit && m.id === lk.hit ? ' hit' : ''));
    const who = div('lwho');
    who.appendChild(span('', m.sender));
    who.appendChild(span('', m.time));
    const pin = span('lpin', '收进池子');
    pin.title = '把这条消息收进池子';
    pin.addEventListener('click', () => pinLarkMsg(m));
    who.appendChild(pin);
    const body = div('lbody');
    // 卡片消息（群里几乎全是这个）：服务端已经把 <card title> 拆成首行【标题】，
    // 这里把标题提出来做卡片头，正文另起一块——不然一坨文字看不出是张卡片。
    const card = m.mtype === 'interactive' && /^【[^】]*】/.test(m.text || '');
    if (card) {
      const nl = m.text.indexOf('\n');
      const head = m.text.slice(1, (nl < 0 ? m.text.length : nl) - 1);
      body.classList.add('lcard');
      const h = div('lcard-head');
      h.innerHTML = inlineLark(escH(head), m);
      const b = div('lcard-body');
      b.innerHTML = mdLark(nl < 0 ? '' : m.text.slice(nl + 1), m);
      body.appendChild(h);
      body.appendChild(b);
    } else {
      body.innerHTML = mdLark(m.text, m);
    }
    row.addEventListener('contextmenu', ev => {
      ev.preventDefault();
      larkMsgMenu(m, ev.clientX, ev.clientY);
    });
    row.appendChild(who);
    row.appendChild(body);
    box.appendChild(row);
  });
  wireLarkImgs(box);   // 可见的图片占位喂进下载队列
  // 定位模式下把那条消息滚到视野中央（只滚一次，之后轮询来的新消息不再抢视口）
  const hitRow = lk.hit ? box.querySelector('.lmsg.hit') : null;
  if (hitRow && !lk.hitAt) {
    lk.hitAt = 1;
    if (!RM) hitRow.classList.add('flash');   // 闪一下只在第一次
    hitRow.scrollIntoView({ block: 'center' });
  } else if (atBottom && !lk.hit) {
    box.scrollTop = box.scrollHeight;
  }
}

// ---------- 池子里的飞书条目 → 定位到真实会话 / 消息 ----------
// 会话条目：id 就在 ext 里（lark-chat:<id>）。
// 消息条目：ext 是消息 id，会话 id 存在 meta.chatId（本轮起记）；老条目只有
// 会话名 meta.chat，按名字反查一次。拿到会话就选中它，再往上翻历史找那条消息。
async function showLarkItem(n) {
  showView('viewLark');
  if (lk.forItem === n.id) {   // 已经定位过这条，别在每次 refresh 时重跳
    renderLark();
    return;
  }
  lk.forItem = n.id;
  renderLark();
  try {
    const isMsg = n.kind === 'lark-msg';
    const meta = n.meta || {};
    const mid = isMsg ? String(n.ext || '').replace(/^lark-msg:/, '') : '';
    const nameHint = isMsg ? (meta.chat || '') : n.label;
    let cid = isMsg ? (meta.chatId || '')
                    : String(n.ext || '').replace(/^lark-chat:/, '');
    if (!cid && nameHint) cid = await resolveChatId(nameHint);
    if (lk.forItem !== n.id) return;   // 期间用户又选了别的
    if (!cid) {
      lk.cur = null;
      lk.err = nameHint
        ? `没能定位到会话「${nameHint}」——它可能已退群或改了名。右上「打开」可以直接去飞书客户端。`
        : '这条记录里没有会话信息，右上「打开」可以直接去飞书客户端。';
      renderLarkMsgs();
      return;
    }
    const known = lk.chats.find(x => x.id === cid);
    const c = known || {
      id: cid,
      name: nameHint || '会话',
      ref: isMsg ? '' : (n.ref || ''),
    };
    await selectLarkChat(c, mid);
    if (mid && lk.forItem === n.id) await huntMsg(mid);
  } catch (e) {
    lk.err = '定位失败：' + e.message;
    renderLarkMsgs();
  }
}

// 只有会话名的老条目：先在已加载列表里找，再走一次服务端搜索
async function resolveChatId(name) {
  const local = lk.chats.find(c => c.name === name);
  if (local) return local.id;
  try {
    const r = await call('lark.chats', { query: name }, { silent: true });
    const list = r.chats || [];
    const exact = list.find(c => c.name === name) || list[0];
    return exact ? exact.id : '';
  } catch (e) {
    return '';
  }
}

// 目标消息未必在最新一页里：往上翻历史找它（最多 8 页，够翻几百条）
async function huntMsg(mid) {
  for (let i = 0; i < 8; i++) {
    if (lk.hit !== mid) return;   // 用户已经切走
    if (lk.msgs.some(m => m.id === mid)) {
      renderLarkMsgs();           // 命中：滚到它并高亮
      return;
    }
    if (!lk.msgsMore || !lk.msgsTok) break;
    await loadOlderMsgs();
  }
  if (lk.hit === mid && !lk.msgs.some(m => m.id === mid))
    toast('这条消息不在最近的历史里，已定位到会话；继续向上滚可再翻');
}

async function pinLarkMsg(m) {
  try {
    const r = await call('item.addmany', { items: [{
      label: plainFirstLine(m.text, 40) || (m.sender + ' 的消息'),
      ref: m.applink || '',
      kind: 'lark-msg',
      note: '',
      ext: 'lark-msg:' + m.id,
      meta: {
        sender: m.sender, chat: lk.curName, chatId: lk.cur || '', time: m.time,
        excerpt: plainFirstLine(m.text, 120),
      },
    }] });
    toast(r.added ? '已收进池子' : '池子里已有，刷新了内容');
    await refresh();
  } catch (e) {
    toast('收藏失败：' + e.message, true);
  }
}

async function pinLarkChat(c) {
  const id = c ? c.id : lk.cur;
  const name = c ? c.name : lk.curName;
  const ref = c ? c.ref : lk.curRef;
  if (!id) return;
  try {
    const r = await call('item.addmany', { items: [{
      label: name,
      ref,
      kind: 'lark-chat',
      note: '',
      ext: 'lark-chat:' + id,
      meta: {},
    }] });
    toast(r.added ? '会话已收进池子' : '池子里已有这个会话');
    await refresh();
  } catch (e) {
    toast('收藏失败：' + e.message, true);
  }
}

function plainFirstLine(t, cap) {
  const line = (t || '').split('\n').find(l => l.trim()) || '';
  const s = line.trim().replace(/^【|】$/g, '');
  return s.length > cap ? s.slice(0, cap) + '…' : s;
}

// 输入框的自定义右键菜单（默认菜单全局屏蔽了，粘贴/复制走这里；
// 壳侧已放行 127.0.0.1 的 clipboard-read 权限）
function inputMenu(inp, x, y) {
  const selText = () => inp.value.slice(inp.selectionStart, inp.selectionEnd);
  openMenu(x, y, [
    { label: '粘贴', fn: async () => {
        try {
          const t = await navigator.clipboard.readText();
          if (!t) return;
          inp.focus();
          inp.setRangeText(t, inp.selectionStart, inp.selectionEnd, 'end');
          inp.dispatchEvent(new Event('input', { bubbles: true }));
        } catch (e) { toast('读剪贴板失败（权限被拒？）', true); }
      } },
    { label: '复制', fn: async () => {
        const t = selText() || inp.value;
        if (!t) return;
        try {
          await navigator.clipboard.writeText(t);
          toast('已复制');
        } catch (e) { toast('复制失败', true); }
      } },
    { label: '剪切', fn: async () => {
        const t = selText();
        if (!t) return;
        try {
          await navigator.clipboard.writeText(t);
          inp.focus();
          inp.setRangeText('', inp.selectionStart, inp.selectionEnd, 'end');
          inp.dispatchEvent(new Event('input', { bubbles: true }));
        } catch (e) { toast('剪切失败', true); }
      } },
    '-',
    { label: '全选', fn: () => { inp.focus(); inp.select(); } },
  ]);
}

async function sendLarkMsg() {
  const inp = $('#larkInput');
  const t = inp.value.trim();
  if (!t || !lk.cur) return;
  $('#larkSend').disabled = true;
  try {
    await call('lark.send', { chat: lk.cur, text: t });
    inp.value = '';
    await loadLarkMsgs();
  } catch (e) {
    toast('发送失败：' + e.message, true);
  } finally {
    $('#larkSend').disabled = !lk.cur;
  }
}

// ================================================================ 顶栏
// 顶栏就是**窗口标题栏**（壳把系统那条 caption 吃掉了）。这里管三件事：
//   ① 把「标题栏多高 + 哪几块有控件」上报给壳 —— 壳靠它判 HTCAPTION / HTCLIENT，
//      不报的话要么拖不动窗口，要么按钮点不着；
//   ② 搜索改成"放大镜 → 搜索层"（照 CC desktop，不常驻输入框占地方）；
//   ③ 前进 / 后退走**选中历史**（这个应用里"导航"就是在条目之间跳）。

// 顶栏拖动 = **网页主动请求**，不是靠 WM_NCHITTEST。
// WebView2 的子窗铺满客户区，鼠标消息进的是子窗，父窗压根收不到 NCHITTEST——
// 所以这里在可拖区按下时让宿主去 ReleaseCapture + WM_NCLBUTTONDOWN(HTCAPTION)，
// 之后拖动/贴边分屏/Aero Snap 全是系统原生行为。（v2.16 那版判 HTCAPTION 的
// 代码在"我们自己 SendMessage 去问"时答得对，真鼠标却永远走不到，见坑 AI。）
function wireWindowDrag() {
  const bar = $('#topbar');
  if (!bar) return;
  bar.addEventListener('mousedown', ev => {
    const host = shellHost();
    if (!host || ev.button !== 0) return;
    if (ev.target.closest('.nodrag')) return;      // 按钮/输入框自己处理
    // 上边缘那 4px：这条边现在是客户区（只有左右下留给了系统），拉伸也得我们发
    if (ev.clientY <= 4) {
      host.postMessage({ op: 'win.resize', edge: 'top' });
      return;
    }
    host.postMessage({ op: 'win.drag' });
  });
  bar.addEventListener('dblclick', ev => {
    const host = shellHost();
    if (!host || ev.target.closest('.nodrag')) return;
    host.postMessage({ op: 'win.max' });
  });
}

// ---- 搜索层 ----
function openSearch() {
  $('#searchOverlay').hidden = false;
  const i = $('#search');
  i.focus();
  i.select();
  renderSearchHits();
  shellVeilSync();
}

function closeSearch(clear) {
  $('#searchOverlay').hidden = true;
  if (clear) {
    $('#search').value = '';
    ui.ftext = '';
    renderPool();
  }
  shellVeilSync();
}

// 搜索层里直接列命中项：点一下就选中并关层（比"筛列表再去侧栏找"快）
function renderSearchHits() {
  const box = $('#searchHits');
  const q = $('#search').value.trim();
  box.innerHTML = '';
  if (!q) {
    box.appendChild(div('hint', '　输入关键词；回车按它筛选侧栏列表。'));
    return;
  }
  const hits = state ? state.items.filter(matchText).slice(0, 40) : [];
  if (!hits.length) {
    box.appendChild(div('hint', '　没有匹配的条目。'));
    return;
  }
  hits.forEach(n => {
    const row = div('shit ' + kindOf(n.kind).cls);
    row.appendChild(ring());
    row.appendChild(span('sname', n.label));
    row.appendChild(span('spacer'));
    row.appendChild(span('skind', kindOf(n.kind).t));
    row.addEventListener('click', () => {
      closeSearch(false);
      focusItem(n.id);
    });
    box.appendChild(row);
  });
}

// ---- 选中历史（前进 / 后退）----
const navHist = { stack: [], at: -1, muted: false };

function navPush(id) {
  if (navHist.muted) return;
  if (navHist.stack[navHist.at] === id) return;
  navHist.stack = navHist.stack.slice(0, navHist.at + 1);
  navHist.stack.push(id);
  if (navHist.stack.length > 100) navHist.stack.shift();
  navHist.at = navHist.stack.length - 1;
  reflectNav();
}

function navGo(delta) {
  const to = navHist.at + delta;
  if (to < 0 || to >= navHist.stack.length) return;
  navHist.at = to;
  const id = navHist.stack[to];
  navHist.muted = true;
  if (id && state.itemById[id]) focusItem(id);
  else {
    ui.focus = null;
    reflectFocus();
    reflectGraphSel();
    renderInspector();
  }
  navHist.muted = false;
  reflectNav();
}

function reflectNav() {
  const b = $('#btnBack'), f = $('#btnFwd');
  if (b) b.disabled = navHist.at <= 0;
  if (f) f.disabled = navHist.at >= navHist.stack.length - 1;
}

// ================================================================ wiring

function wire() {
  $('#search').addEventListener('input', () => {
    ui.ftext = $('#search').value;
    renderPool();
    renderSearchHits();
  });
  $('#search').addEventListener('keydown', ev => {
    if (ev.key === 'Enter') closeSearch(false);
  });
  $('#btnSearch').addEventListener('click', openSearch);
  $('#searchClose').addEventListener('click', () => closeSearch(true));
  $('#searchOverlay').addEventListener('click', ev => {
    if (ev.target === $('#searchOverlay')) closeSearch(false);
  });
  // 菜单钮 = 底栏那个 ⌄ 菜单（同一份内容，两个入口）
  $('#btnMenu').addEventListener('click', ev => {
    ev.stopPropagation();
    const r = $('#btnMenu').getBoundingClientRect();
    openMenu(r.left, r.bottom + 6, [...wsMenu(), '-', ...sideBottomMenu()]);
  });
  $('#btnBack').addEventListener('click', () => navGo(-1));
  $('#btnFwd').addEventListener('click', () => navGo(1));
  reflectNav();

  // 窗口按钮只在原生壳里有意义
  if (shellHost()) {
    $('#winbtns').hidden = false;
    $('#winMin').addEventListener('click', () => shellHost().postMessage({ op: 'win.min' }));
    $('#winMax').addEventListener('click', () => shellHost().postMessage({ op: 'win.max' }));
    $('#winClose').addEventListener('click', () => shellHost().postMessage({ op: 'win.close' }));
  }
  wireWindowDrag();
  startFsPoll();
  $('#actLark').addEventListener('click', () => {
    ui.mode = 'lark';
    ui.focus = null;
    lk.forItem = '';
    lk.hit = '';
    reflectFocus();
    reflectGraphSel();
    renderInspector();
  });
  // 小飞书面板
  let lkSearchT = 0;
  $('#larkSearch').addEventListener('input', () => {
    clearTimeout(lkSearchT);
    lkSearchT = setTimeout(() => {
      lk.q = $('#larkSearch').value.trim();
      loadLarkChats(true);
    }, 400);
  });
  $('#larkChatsReload').addEventListener('click', () => loadLarkChats(true));
  $('#larkSend').addEventListener('click', sendLarkMsg);
  $('#larkInput').addEventListener('keydown', ev => {
    if (ev.key === 'Enter' && !ev.shiftKey && !ev.isComposing) {
      ev.preventDefault();
      sendLarkMsg();
    }
  });
  $('#larkPin').addEventListener('click', () => pinLarkChat(null));
  $('#larkOpenChat').addEventListener('click', () => {
    if (lk.curRef) call('sys.open', { url: lk.curRef }).catch(e => toast(e.message, true));
  });
  $('#larkMsgs').addEventListener('click', ev => {
    const a = ev.target.closest('a[data-url]');
    if (a) {
      ev.preventDefault();
      call('sys.open', { url: a.dataset.url }).catch(e => toast(e.message, true));
      return;
    }
    // 图片占位：点一下才真的下载（失败过的再点 = 重试）
    const ph = ev.target.closest('.limg-ph[data-key]');
    if (ph) {
      imgSeen.delete(ph.dataset.key);
      delete ph.dataset.err;
      ph.textContent = '图片加载中…';
      imgQueue.push({ key: ph.dataset.key, msg: ph.dataset.msg });
      imgPump();
      return;
    }
    // 群名片：点一下切到那个会话
    const cc = ev.target.closest('.lchat-card[data-chat]');
    if (cc) {
      const id = cc.dataset.chat;
      const known = lk.chats.find(x => x.id === id);
      lk.forItem = '';
      selectLarkChat(known || { id, name: cc.textContent.replace(/^👥\s*/, '') });
      return;
    }
    // 文件：点了才下载（可能很大），落盘后交给系统打开
    const f = ev.target.closest('.lfile[data-key]');
    if (f) {
      const old = f.textContent;
      f.textContent = '📎 下载中…';
      call('lark.resource', { msg: f.dataset.msg, key: f.dataset.key, type: 'file' })
          .then(r => {
            f.textContent = old;
            toast('已存到 ' + r.path);
          })
          .catch(() => { f.textContent = old; });
    }
  });
  // 滚动加载：消息滚到顶 = 拉历史；会话列表滚到底 = 翻下一页
  $('#larkMsgs').addEventListener('scroll', () => {
    if ($('#larkMsgs').scrollTop < 60) loadOlderMsgs();
  });
  $('#larkChats').addEventListener('scroll', () => {
    const b = $('#larkChats');
    if (b.scrollHeight - b.scrollTop - b.clientHeight < 80) loadMoreChats();
  });
  $('#sbHelp').addEventListener('click', () => ($('#help').hidden = false));
  $('#sbTheme').addEventListener('click', () => toggleTheme());
  $('#sbSettings').addEventListener('click', ev => {
    ev.stopPropagation();
    openSettings();
  });
  $('#sbMain').addEventListener('click', ev => {
    ev.stopPropagation();
    const r = $('#sbMain').getBoundingClientRect();
    openMenu(r.left, r.top - 6, sideBottomMenu(), { up: true });
  });
  refreshSideBottom();

  // 折叠分区
  document.querySelectorAll('.side-head[data-sec]').forEach(h => {
    const key = 'tl.sec.' + h.dataset.sec;
    if (localStorage.getItem(key) === '1') h.classList.add('closed');
    h.addEventListener('click', ev => {
      if (ev.target.closest('button')) return;
      h.classList.toggle('closed');
      localStorage.setItem(key, h.classList.contains('closed') ? '1' : '');
    });
  });

  // 平铺 / 标签视图的**空白处**右键：新条目的入口就在这儿（侧栏按钮已退役）
  $('#poolWrap').addEventListener('contextmenu', ev => {
    if (ev.target.closest('.prow, .grow, .lentry')) return;   // 行有自己的菜单
    ev.preventDefault();
    openMenu(ev.clientX, ev.clientY, blankMenuEntries());
  });
  // 透镜栏空白处右键 = 新建过滤器
  $('#secLens').addEventListener('contextmenu', ev => {
    if (ev.target.closest('.lentry')) return;
    ev.preventDefault();
    openMenu(ev.clientX, ev.clientY, [
      { label: '＋ 新建过滤器…', fn: () => newLens() },
      ...(state.active ? [{ label: '回到「无」（不过滤）', fn: () => activateLens('') }] : []),
    ]);
  });

  // ---- 过滤器挑选对话框 ----
  $('#pickOk').addEventListener('click', pickSubmit);
  $('#pickCancel').addEventListener('click', () => closePick(null));
  $('#pick').addEventListener('click', ev => {
    if (ev.target === $('#pick')) closePick(null);
  });
  $('#pickSearch').addEventListener('input', renderPick);
  $('#pickName').addEventListener('keydown', ev => {
    if (ev.key === 'Enter') pickSubmit();
  });
  $('#pickSearch').addEventListener('keydown', ev => {
    if (ev.key === 'Enter') pickSubmit();
  });

  // ---- 顶栏：折叠 / 展开侧栏（照 CC desktop）----
  const sideToggle = () => {
    const on = !document.body.classList.contains('sidehid');
    document.body.classList.toggle('sidehid', on);
    localStorage.setItem('tl.sidehid', on ? '1' : '');
    setTimeout(reframe, 260);   // 等宽度过渡跑完，再把原生预览的矩形重新量一遍
  };
  $('#btnSide').addEventListener('click', sideToggle);
  if (localStorage.getItem('tl.sidehid') === '1') document.body.classList.add('sidehid');

  $('#btnNewSys').addEventListener('click', ev => {
    ev.stopPropagation();
    newLens();
  });

  // 三个页签只换侧栏内容，主区域该显示什么不受影响（链路图不再抢主区域）
  document.querySelectorAll('#viewSeg button').forEach(b =>
    b.addEventListener('click', () => {
      if (ui.view === b.dataset.view) return;
      ui.view = b.dataset.view;
      localStorage.setItem('tl.view', ui.view);
      if (ui.view === 'dag') ui.vb = null;   // 每次进图重新取景
      renderPool();
    }));

  // inspector
  $('#insEditText').addEventListener('click', () => {
    const n = ui.focus && state.itemById[ui.focus];
    if (n) openEdit(n);
  });
  $('#pvNoticeX').addEventListener('click', hidePvNotice);
  $('#pvReload').addEventListener('click', () => {
    if (shellHost()) shellHost().postMessage({ op: 'preview.reload' });
    hidePvNotice();
  });
  // 客户端不响应深链时唯一有效的办法：把它重启一遍（实测，见坑 AF）
  $('#pvRestartLark').addEventListener('click', async () => {
    const yes = await askYes('重启飞书客户端？',
        '客户端跑久了会不再处理 taglens 发过去的授权深链（连普通的"打开会话"'
        + '也一样吞掉）。重启它就恢复。会关掉飞书窗口再拉起来，聊天记录不受影响。');
    if (!yes) return;
    try {
      const r = await call('lark.restartclient');
      toast(`飞书客户端已重启（${r.exe.split('\\').pop()}）：等它起来后再点一次「立即授权」`);
    } catch (e) { /* call() 已 toast */ }
  });
  $('#docBody').addEventListener('click', ev => {
    const a = ev.target.closest('a[data-url]');
    if (!a) return;
    ev.preventDefault();
    call('sys.open', { url: a.dataset.url }).catch(e => toast(e.message, true));
  });
  window.reloadPreview = () => {
    const n = ui.focus && state.itemById[ui.focus];
    if (!n) return;
    if (shellHost() && preview.pane && !isApplink(n.ref)) {
      shellHost().postMessage({ op: 'preview.reload' });   // 重载预览当前页
      return;
    }
    const p = probeCache[n.id];
    if (p && !p.embeddable && previewAlive() && !isApplink(n.ref)) {
      preview.url = '';           // 分屏态：强制重导航同一链接
      navPreview(n.ref);
      return;
    }
    delete probeCache[n.id];
    $('#insFrame').dataset.for = '';
    showWeb(n);
  };
  $('#webSplit').addEventListener('click', () => {
    const n = ui.focus && state.itemById[ui.focus];
    if (!n) return;
    if (openPreview(n.ref)) showWeb(n);   // 重画成「已在分屏窗」态
  });
  $('#webFocus').addEventListener('click', () => {
    if (previewAlive()) preview.win.focus();
  });
  $('#webRedock').addEventListener('click', () => {
    const n = ui.focus && state.itemById[ui.focus];
    redockPreview(n ? n.ref : '');
  });
  window.addEventListener('pagehide', () => {
    try {
      if (preview.win) preview.win.close();   // 主页面关闭/刷新时别留孤儿窗
    } catch (e) { /* ignore */ }
  });

  // 网页默认右键菜单一律屏蔽（含输入框——粘贴走自定义菜单）。
  // 有自定义菜单的地方（条目行/标签/图节点/消息行）各自 preventDefault + 开菜单。
  document.addEventListener('contextmenu', ev => {
    ev.preventDefault();
    if (gLink) {                 // 连线中右键 = 取消（图上那两个处理器已先停传播）
      linkCancel();
      return;
    }
    const inp = ev.target.closest('input, textarea');
    if (inp) inputMenu(inp, ev.clientX, ev.clientY);
  });

  wireShell();
  $('#webOpen').addEventListener('click', () => {
    const n = ui.focus && state.itemById[ui.focus];
    if (n) openItem(n);
  });
  $('#webCopy').addEventListener('click', async () => {
    const n = ui.focus && state.itemById[ui.focus];
    if (!n) return;
    try {
      await navigator.clipboard.writeText(n.ref);
      toast('已复制');
    } catch (e) {
      toast('复制失败', true);
    }
  });

  // graph controls：「← 全部」= 退出聚焦并把镜头拉回全图（双击空白同路）
  $('#crumbAll').addEventListener('click', () => graphUnfocus());
  $('#btnFit').addEventListener('click', () => {
    if (GG) GG.camT = 0;
    fit();
  });

  // add dialog
  document.querySelectorAll('#addTabs button').forEach(b =>
    b.addEventListener('click', () => switchAddTab(b.dataset.tab)));
  $('#addOk').addEventListener('click', submitAdd);
  $('#addCancel').addEventListener('click', () => ($('#add').hidden = true));
  $('#add').addEventListener('click', ev => {
    if (ev.target.id === 'add') $('#add').hidden = true;
  });
  $('#addToImport').addEventListener('click', () => {
    $('#add').hidden = true;
    openImport();
  });
  $('#addImgPick').addEventListener('click', () => $('#addImgFile').click());
  $('#addImgFile').addEventListener('change', () => {
    const f = $('#addImgFile').files[0];
    if (f && f.type.startsWith('image/')) setPendingImg(f);
  });
  ['addUrlRef', 'addFileRef', 'addTagLabel'].forEach(id =>
    $('#' + id).addEventListener('keydown', ev => {
      if (ev.key === 'Enter') {
        ev.preventDefault();
        submitAdd();
      }
    }));

  // edit dialog
  $('#editOk').addEventListener('click', saveEdit);
  $('#editCancel').addEventListener('click', () => {
    $('#edit').hidden = true;
    editState = null;
  });
  $('#edit').addEventListener('click', ev => {
    if (ev.target.id === 'edit') {
      $('#edit').hidden = true;
      editState = null;
    }
  });

  // paste
  document.addEventListener('paste', ev => {
    const f = [...(ev.clipboardData?.files || [])].find(f => f.type.startsWith('image/'));
    if (!f) return;
    if (!$('#add').hidden) {
      ev.preventDefault();
      switchAddTab('image');
      setPendingImg(f);
      return;
    }
    if (!$('#dlg').hidden || !$('#imp').hidden || !$('#help').hidden || !$('#edit').hidden) return;
    ev.preventDefault();
    pasteImageDirect(f);
  });

  // generic dialogs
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

  // import
  document.querySelectorAll('#impTabs button').forEach(b =>
    b.addEventListener('click', () => switchImpTab(b.dataset.tab)));
  $('#btnImpFetch').addEventListener('click', impFetch);
  $('#impQuery').addEventListener('keydown', ev => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      impFetch();
    }
  });
  $('#impAdd').addEventListener('click', impAdd);
  $('#impCancel').addEventListener('click', () => ($('#imp').hidden = true));
  $('#imp').addEventListener('click', ev => {
    if (ev.target.id === 'imp') $('#imp').hidden = true;
  });

  $('#helpClose').addEventListener('click', () => ($('#help').hidden = true));
  $('#help').addEventListener('click', ev => {
    if (ev.target.id === 'help') $('#help').hidden = true;
  });

  $('#btnRetry').addEventListener('click', refresh);
  $('#btnConnClose').addEventListener('click', hideConn);
  $('#conn').addEventListener('click', ev => {
    if (ev.target.id === 'conn') hideConn();
  });

  document.addEventListener('mousedown', ev => {
    if (menuOpen() && !inMenu(ev.target))
      closeMenu();
  });

  // 按住快捷键（默认 Alt）= 进连线预备态：非标签点变淡、标签点亮起，
  // 在任意点上按下就起线。只在「链路图」页签可见、焦点不在输入框时生效。
  window.addEventListener('keydown', ev => {
    if (gLink || linkKey === 'none' || ev.repeat) return;
    if (ev.key !== linkKeyDef().key) return;
    if ($('#graphWrap').hidden || menuOpen()) return;
    if (ev.target && ev.target.closest && ev.target.closest('input, textarea')) return;
    if (linkKey === 'alt') ev.preventDefault();   // 别让 Alt 去激活浏览器菜单栏
    linkArm(true);
  });
  window.addEventListener('keyup', ev => {
    if (ev.key === linkKeyDef().key) linkArm(false);
  });
  window.addEventListener('blur', () => linkArm(false));

  // 设置台
  loadKeys();
  $('#setClose').addEventListener('click', closeSettings);
  $('#settings').addEventListener('click', ev => {
    if (ev.target.id === 'settings') closeSettings();
  });
  $('#setSearch').addEventListener('input', renderSettings);
  // 按键录制：在设置台里按下任意组合就绑给正在录制的那一项
  window.addEventListener('keydown', ev => {
    if ($('#settings').hidden || !setCapture) return;
    if (ev.key === 'Escape') {
      setCapture = null;
      renderSettings();
      return;
    }
    const combo = comboOf(ev);
    if (!combo) return;                 // 光按修饰键还不算
    ev.preventDefault();
    ev.stopPropagation();
    const clash = KEYMAP.find(k => k.id !== setCapture && keyBinds[k.id] === combo);
    if (clash) {
      toast(`${combo} 已经绑给「${clash.name}」了`, true);
      return;
    }
    keyBinds[setCapture] = combo;
    saveKeys();
    setCapture = null;
    renderSettings();
    toast('已绑定 ' + combo);
  }, true);

  // 全局快捷键分派（输入框里不触发；ESC 走下面那条链）
  window.addEventListener('keydown', ev => handleKey(ev));

  if (localStorage.getItem('tl.reduce') === '1')
    document.documentElement.classList.add('reduce');

  window.addEventListener('keydown', ev => {
    if (ev.key !== 'Escape') return;
    if (!$('#settings').hidden) {
      closeSettings();
      return;
    }
    if (gLink) linkCancel();
    else if (menuOpen()) closeMenu();
    else if (!$('#conn').hidden) hideConn();
    else if (!$('#searchOverlay').hidden) closeSearch(false);
    else if (!$('#pick').hidden) closePick(null);
    else if (!$('#dlg').hidden) closeDlg(dlgState && dlgState.withInput ? null : false);
    else if (!$('#add').hidden) $('#add').hidden = true;
    else if (!$('#edit').hidden) {
      $('#edit').hidden = true;
      editState = null;
    } else if (!$('#imp').hidden) $('#imp').hidden = true;
    else if (!$('#help').hidden) $('#help').hidden = true;
    else if (graphUnfocus()) {     // 先退图里的聚焦
      /* graphUnfocus 自己判断有没有可退的 */
    } else if (ui.focus) {         // 再退主区域的选中
      ui.focus = null;
      reflectFocus();
      reflectGraphSel();
      renderInspector();
    }
  });

  // 拖拽提示条跟着指针走；拖到列表以外（没人 preventDefault）就提示"放这儿没用"
  document.addEventListener('dragover', ev => {
    if (!dragItem) return;
    moveDragTip(ev.clientX, ev.clientY);
    // ev.target 可能是 document 本身（没有 closest），别想当然
    const inPool = ev.target && ev.target.closest && ev.target.closest('#poolList');
    if (!ev.defaultPrevented && !inPool) {
      clearDropMarks();
      dragTip('松手不会有变化');
    }
  });
  document.addEventListener('drop', () => {
    clearDropMarks();
    dragTip(null);
  });

  wireLensDrop();
  wireGraphNav();
  wireMarquee($('#side'));
  wireSideResize();
  window.addEventListener('resize', () => {
    if (ui.vb) applyVb();
  });
  new ResizeObserver(() => reframe()).observe($('#graphWrap'));
}

// 壳内：内容区尺寸变了（拖侧栏/缩放窗口）就把矩形重新量给宿主；
// 预览导航失败时宿主会回报，弹 toast 而不是白屏干瞪眼。幂等，可重复调。
let shellWired = false;
function wireShell() {
  const host = shellHost();
  if (!host || shellWired) return;
  shellWired = true;
  new ResizeObserver(() => {
    if (preview.pane && preview.url) shellSync(preview.url);
  }).observe($('#pvHost'));
  host.addEventListener('message', ev => {
    const d = ev.data || {};
    if (d.ev === 'pvnav' && d.ok === false && preview.pane)
      toast(`预览加载失败（错误码 ${d.err}）：可点「打开」用浏览器看`, true);
    // 预览里刚把一条深链交给了客户端。飞书的**设备可信授权**走这条路，而且
    // 客户端处理成功时是静默的（不弹窗），所以这里必须自己给出下一步。
    if (d.ev === 'extlink' && d.kind === 'bind_device') pvNotice('bind_device');
    if (d.ev === 'winstate') document.body.classList.toggle('winmax', !!d.max);
  });
  // 菜单/对话框的 hidden 一变就同步「掀帘」状态（预览别盖住弹层）
  const mo = new MutationObserver(shellVeilSync);
  VEIL_LAYERS.forEach(s => {
    const el = $(s);
    if (el) mo.observe(el, { attributes: true, attributeFilter: ['hidden'] });
  });
}

// ================================================================ marquee & side resize

// 标题过长时，悬停行 -> 标题来回滚动（量好溢出距离再点火，速度随距离）
function wireMarquee(root) {
  if (RM) return;
  let live = null;
  const stop = () => {
    if (!live) return;
    const el = live.querySelector('.mq.on');
    if (el) el.classList.remove('on');
    live = null;
  };
  root.addEventListener('mouseover', ev => {
    const row = ev.target.closest('.prow, .grow, .rentry, .lentry, .side-action');
    if (row === live) return;
    stop();
    if (!row || !root.contains(row)) return;
    const box = row.querySelector('.mq');
    if (!box || !box.firstElementChild) return;
    const d = Math.ceil(box.firstElementChild.getBoundingClientRect().width - box.clientWidth);
    if (d <= 2) return;
    box.style.setProperty('--mq-d', -(d + 6) + 'px');
    box.style.setProperty('--mq-t', Math.min(14, 1.6 + d / 26).toFixed(2) + 's');
    box.classList.add('on');
    live = row;
  });
  root.addEventListener('mouseout', ev => {
    if (!live) return;
    if (ev.relatedTarget && live.contains(ev.relatedTarget)) return;
    stop();
  });
}

// CCD 式侧栏拖宽：右缘把手，拖动改宽、双击复原；宽度记入 localStorage
function wireSideResize() {
  const side = $('#side');
  const bar = $('#sideResize');
  const clampW = w => Math.max(208, Math.min(480, w));
  const saved = parseInt(localStorage.getItem('tl.sidew'), 10);
  if (saved) side.style.width = clampW(saved) + 'px';
  let st = null;
  bar.addEventListener('mousedown', ev => {
    st = { x: ev.clientX, w: side.getBoundingClientRect().width };
    document.body.classList.add('resizing');   // 顺带关掉 iframe 的鼠标事件，别吃掉 mousemove
    ev.preventDefault();
  });
  window.addEventListener('mousemove', ev => {
    if (!st) return;
    side.style.width = clampW(st.w + ev.clientX - st.x) + 'px';
  });
  window.addEventListener('mouseup', () => {
    if (!st) return;
    st = null;
    document.body.classList.remove('resizing');
    localStorage.setItem('tl.sidew', parseInt(side.style.width, 10) || 272);
  });
  bar.addEventListener('dblclick', () => {
    side.classList.add('wtween');
    side.style.width = '272px';
    localStorage.setItem('tl.sidew', 272);
    setTimeout(() => side.classList.remove('wtween'), 300);
  });
}

// ================================================================ boot

(function boot() {
  const warn = $('#bootWarn');
  if (warn) warn.hidden = true;
  lkRestore();   // 上次存下的飞书消息先进内存：reload 后跳转还是"瞬间"的
  wire();
  // 壳内：UI 重载后 JS 侧分屏状态归零，让右侧视图也收起对齐
  if (shellHost()) shellHost().postMessage({ op: 'preview.close' });
  if (location.protocol !== 'http:' && location.protocol !== 'https:') {
    showConn();
    return;
  }
  refresh();
})();
