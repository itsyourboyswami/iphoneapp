'use strict';
// Screens of the RGBMix app. The phone side is reached through Native.*, and answers through App.on().
const $ = (s, r = document) => r.querySelector(s), app = $('#app'), sheet = $('#sheet'), toastBox = $('#toast');
const esc = (s) => String(s).replace(/[&<>"']/g, (c) => '&#' + c.charCodeAt(0) + ';');
const MINQ = 40, MAXQ = 100;
const S = { screen: '', photos: [], byId: {}, sel: [], access: 'ask', cur: 0, q: MINQ, lib: [], results: [], mode: 'jpg', left: '', move: true, jpg: true, agreed: false, managed: false, manageable: false, page: 0, told: false, viewId: '', from: 'library', foreign: null };
const known = {};                       // what we learned about each photo: {bytes, pts, exact:{q:{bytes,score,img}}, orig}

const size = (b) => b >= 999500 ? (b / 1e6).toFixed(2) + ' MB' : Math.max(1, Math.round(b / 1000)) + ' KB';
const count = (n, w = 'photo') => n + ' ' + w + (n === 1 ? '' : 's');
const word = (s) => s >= 100 ? 'Original' : s >= 85 ? 'Like original' : s >= 70 ? 'Very good' : s >= 60 ? 'Good' : s >= 45 ? 'Fair' : 'Low';
const LEAVE = { motion: 'Live photo', moving: 'Animation', clear: 'See-through', raw: 'Raw file', burst: 'Burst', already: 'Done before' };
const smaller = (was, now) => !was ? 0 : Math.max(0, Math.round(100 - 100 * now / was));
const WHY = { toobig: 'This photo is too large for the app (over 26 megapixels).', unreadable: 'This photo could not be read.', full: 'Your phone is out of space.', missing: 'This photo is no longer on your phone.', denied: 'RGBMix has no access to your photos. Allow it in Settings, or pick photos one by one.', noplace: 'Without that permission your photos would lose the place where they were taken, so nothing was replaced. Allow it, or keep the originals.', nomanage: 'This phone has no such switch, so Android will ask when photos are replaced.', noengine: 'The squeezing engine could not start on this phone.', failed: 'Something went wrong. Please try again.' };
const ICON = {
  back: '<svg width="20" height="20" viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M12 4l-6 6 6 6"/></svg>',
  close: '<svg width="20" height="20" viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><path d="M5 5l10 10M15 5L5 15"/></svg>',
  tick: '<svg width="14" height="14" viewBox="0 0 14 14" fill="none" stroke="#0c0d10" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M2.5 7.5l3 3 6-7"/></svg>',
  gear: '<svg width="22" height="22" viewBox="0 0 22 22" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" aria-hidden="true"><path d="M3 7h8M17 7h2M3 15h2M11 15h8"/><circle cx="14" cy="7" r="2.6"/><circle cx="8" cy="15" r="2.6"/></svg>',
  grip: '<svg width="20" height="20" viewBox="0 0 20 20" fill="none" stroke="#0c0d10" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M7 5l-5 5 5 5M13 5l5 5-5 5"/></svg>'
};
const thumb = (id) => '/thumb/' + encodeURIComponent(id), libThumb = (id) => '/lib/' + id, pic = (n) => '/f/' + n;
let toastTimer = 0;
function toast(t) { toastBox.textContent = t; toastBox.hidden = false; clearTimeout(toastTimer); toastTimer = setTimeout(() => { toastBox.hidden = true; }, 3800); }
const tabs = (now) => `<div class="tabs"><button data-do="photos" ${now === 'photos' ? 'aria-current="page"' : ''}>Photos</button><button data-do="library" ${now === 'library' ? 'aria-current="page"' : ''}>Squeezed</button></div>`;

function show(name, html) { S.screen = name; stage = null; app.innerHTML = `<div class="screen ${name}">${html}</div>`; }

// ------------------------------------------------------------------ 0 welcome, agreement, settings
const ART = [
  '<svg viewBox="0 0 280 200" fill="none" aria-hidden="true"><rect x="20" y="34" width="240" height="30" rx="4" fill="#6d7280"/><rect x="20" y="78" width="43" height="30" rx="4" fill="#ff7a4d"/><path d="M71 93h178" stroke="#2d3038" stroke-width="2" stroke-dasharray="3 7" stroke-linecap="round"/><path d="M98 188a42 42 0 0 1 41-42" stroke="#4a4e59" stroke-width="5"/><path d="M142 146a42 42 0 0 1 27 11" stroke="#8b909d" stroke-width="5"/><path d="M171 159a42 42 0 0 1 11 29" stroke="#fff" stroke-width="5"/><path d="M140 188l22-23" stroke="#ff7a4d" stroke-width="3" stroke-linecap="round"/><circle cx="140" cy="188" r="4.500" fill="#ff7a4d"/></svg>',
  '<svg viewBox="0 0 280 200" fill="none" aria-hidden="true"><rect x="30" y="30" width="120" height="120" rx="10" stroke="#4a4e59" stroke-width="2" stroke-dasharray="6 7"/><path d="M36 128l30-34 22 24 16-16 40 42" stroke="#4a4e59" stroke-width="2" stroke-linejoin="round"/><rect x="118" y="62" width="120" height="120" rx="10" fill="#1d1f25" stroke="#fff" stroke-width="2.500"/><path d="M119 160l32-36 24 26 17-17 45 46" stroke="#ff7a4d" stroke-width="3" stroke-linejoin="round"/><circle cx="204" cy="94" r="11" fill="#ff7a4d"/></svg>',
  '<svg viewBox="0 0 280 200" fill="none" aria-hidden="true"><rect x="92" y="10" width="96" height="180" rx="16" fill="#1d1f25" stroke="#fff" stroke-width="2.500"/><rect x="104" y="30" width="34" height="34" rx="4" fill="#4a4e59"/><rect x="142" y="30" width="34" height="34" rx="4" fill="#6d7280"/><rect x="104" y="68" width="34" height="34" rx="4" fill="#6d7280"/><rect x="142" y="68" width="34" height="34" rx="4" fill="#4a4e59"/><rect x="121" y="134" width="38" height="29" rx="5" fill="#ff7a4d"/><path d="M129 134v-7a11 11 0 0 1 22 0v7" stroke="#ff7a4d" stroke-width="4"/></svg>'];
const IOS = !!window.IOS;                       // the same screens serve Android and iPhone
const PAGES = [
  ['Photos that take less space', 'RGBMix makes your photos much smaller and keeps them looking good. You see the size and the quality before anything is saved.'],
  ['One photo, not two', 'The smaller photo takes the place of the original, with its date, place and camera details. ' + (IOS ? 'iOS moves the original to Recently Deleted.' : 'The original is deleted, so the space is free at once.')],
  ['Your photos stay with you', 'Everything happens on this phone. ' + (IOS ? 'RGBMix sends nothing anywhere. ' : 'RGBMix has no internet access. ') + 'It needs to see your photos, keep their location, and replace them.']];
const TERMS = `<h2>What RGBMix does</h2><p>When you squeeze a photo, RGBMix saves a smaller version, checks it, ${IOS ? 'and then asks iOS to delete the original. iOS shows its own question once for each group of photos.' : 'and then deletes the original without asking each time.'} You can turn this off in Settings and keep both.</p>
<h2>Smaller means less detail</h2><p>Squeezing removes some fine detail for good. The full original cannot be made again from the smaller photo. HDR brightness${IOS ? ' and the depth of portrait photos are' : ' is'} not kept.</p>
${IOS ? '<h2>Originals are deleted</h2><p>iOS keeps replaced originals in Recently Deleted for up to 30 days. They still use space until then, or until you empty that album. After that, nobody can bring them back. With iCloud Photos, originals are also deleted from iCloud and your other devices.</p>' : '<h2>Originals cannot be restored</h2><p>A replaced original does not go to the trash. It is deleted for good, and neither RGBMix nor your phone can bring it back.</p>'}
<h2>Keep backups</h2><p>Keep a separate copy of any photo you cannot afford to lose. You choose which photos to squeeze and are responsible for backing them up.</p>
<h2>Photos that are left alone</h2><p>${IOS ? 'Animations, bursts, see-through pictures and raw files are not replaced. A Live Photo keeps its motion: only its still picture gets smaller. Earlier edits become permanent.' : 'Live photos, animations, see-through pictures and raw files are not replaced.'}</p>
<h2>Privacy</h2><p>Photos are processed on this phone. RGBMix has ${IOS ? 'no account' : 'no internet access, no account'}, no adverts, and collects nothing.${IOS ? ' If iCloud holds a full photo, iOS downloads it first.' : ''} Photos leave your phone only when you share them.</p>
<h2>No guarantee</h2><p>RGBMix is provided as it is. As far as the law allows, its maker is not liable for lost photos or other damage from using it. Rights that the law gives you stay as they are.</p>
<h2>Contact</h2><p>Pankaj KC, pankajkc.com.np</p>`;
function welcome(p = S.page) {
  S.page = p;
  if (p > 2) {
    show('welcome', `<div class="terms-head"><button data-do="prior" aria-label="Back">${ICON.back}</button><h1>Terms and conditions</h1></div><div class="terms" tabindex="0">${TERMS}</div><div class="accept"><label><input type="checkbox" id="tick"><span class="box">${ICON.tick}</span><span>I have read and accept these terms, and I agree that originals are ${IOS ? 'deleted' : 'deleted for good'} after squeezing.</span></label><button class="big" data-do="agree" disabled>Agree and continue</button></div>`);
    $('#tick').addEventListener('change', (e) => { $('[data-do=agree]').disabled = !e.target.checked; }); return;
  }
  show('welcome', `<div class="art">${ART[p]}</div><div class="say"><h1>${PAGES[p][0]}</h1><p>${PAGES[p][1]}</p></div><div class="turn"><span class="dots" role="img" aria-label="Page ${p + 1} of 3">${[0, 1, 2].map((i) => `<i class="${i === p ? 'lit' : ''}"></i>`).join('')}</span><button class="big" data-do="onward">Next</button></div>`);
  let x0 = null; const el = $('.screen'); el.addEventListener('touchstart', (e) => { x0 = e.touches[0].clientX; }, { passive: true }); el.addEventListener('touchend', (e) => { const d = e.changedTouches[0].clientX - x0; if (d < -60) welcome(p + 1); else if (d > 60 && p) welcome(p - 1); });
}
function settings() {
  const opt = (d, on, t, s) => `<button class="opt" data-do="${d}" role="switch" aria-checked="${on}"><span><b>${t}</b>${s}</span><i class="sw"></i></button>`;
  show('settings', `<div class="terms-head"><button data-do="back" aria-label="Back">${ICON.back}</button><h1>Settings</h1></div><div class="terms">${opt('setmove', S.move, 'Replace originals', S.move ? (IOS ? 'Only the smaller photo stays. The original goes to Recently Deleted.' : 'Only the smaller photo stays. The original is deleted for good.') : 'Off: both photos stay on your phone.')}${opt('setjpg', S.jpg, IOS ? 'Keep in the Photos app' : 'Keep photos in the gallery', S.jpg ? 'Saved as JPG, opens in any app.' : 'Off: saved as RGM. Smallest size, but only RGBMix opens it and it leaves ' + (IOS ? 'the Photos app.' : 'the gallery.'))}${S.manageable ? opt('manage', S.managed, 'Replace without asking', S.managed ? 'Android replaces photos without a question.' : 'Off: Android asks each time.') : ''}<h2>Terms and conditions</h2>${TERMS.replace(/h2>/g, 'h3>')}</div>`);
}
function manageSheet() {
  if (S.told || S.managed || !S.manageable || !S.move || S.screen !== 'photos' || !S.photos.length || !sheet.hidden) return; S.told = true; sheet.hidden = false;
  sheet.innerHTML = '<div class="pane" role="dialog" aria-label="One last switch"><h2>One last switch</h2><p>Android asks each time photos are replaced, unless you allow it once. On the next screen, turn on <b>RGBMix</b>.</p><button class="big" data-do="manage">Open the switch</button><button class="no" data-do="noshare">Not now</button></div>';
}

// ------------------------------------------------------------------ 1 photos
let grown = 0;
function photos() {
  const n = S.photos.length;
  if (!n && S.access !== 'yes' && S.access !== 'some') return show('photos', `<div class="head"><h1>Photos</h1></div><div class="empty"><p>${S.access === 'wait' ? 'Loading your photos…' : 'Choose the photos you want to make smaller. They stay on your phone.'}</p>${S.access === 'wait' ? '' : '<button class="big" data-do="allow">Show my photos</button><button class="big ghost" data-do="pick">Pick photos one by one</button>'}</div>${tabs('photos')}`);
  if (!n) return show('photos', `<div class="head"><h1>Photos</h1></div><div class="empty"><p>No photos found on this phone.</p><button class="big" data-do="pick">Pick photos from another place</button></div>${tabs('photos')}`);
  show('photos', `<div class="head"><h1>Photos</h1><div>${S.access === 'some' ? '<button data-do="allow">Add more</button>' : ''}<button data-do="all"></button><button data-do="settings" aria-label="Settings">${ICON.gear}</button></div></div><div class="grid" id="grid"></div><div class="foot"><button class="big two" data-do="adjust"></button></div>${tabs('photos')}`);
  grown = 0; grow(); $('#grid').addEventListener('scroll', (e) => { const g = e.target; if (g.scrollTop + g.clientHeight * 3 > g.scrollHeight) grow(); }, { passive: true });
  picked();
}
function grow() {
  const g = $('#grid'); if (!g || grown >= S.photos.length) return;
  const on = new Set(S.sel), part = S.photos.slice(grown, grown + 60); grown += part.length;
  g.insertAdjacentHTML('beforeend', part.map((p) => `<button class="cell ${on.has(p.id) ? 'on' : ''}" data-photo="${esc(p.id)}" aria-pressed="${on.has(p.id)}" aria-label="${esc(p.name)}"><img src="${thumb(p.id)}" alt="" loading="lazy"><span class="dot">${ICON.tick}</span><span class="tag" ${p.size ? '' : 'hidden'}>${size(p.size)}</span></button>`).join(''));
}
function picked() {
  const n = S.sel.length, b = $('[data-do=adjust]'), total = S.sel.reduce((a, id) => a + (S.byId[id] ? S.byId[id].size : 0), 0);
  b.disabled = !n; b.innerHTML = n ? `<span>Continue with ${count(n)}</span><span>${total ? size(total) : ''}</span>` : '<span>Choose at least one photo</span>';
  $('[data-do=all]').textContent = n ? 'Clear' : 'Select all'; $('#grid').classList.toggle('some', n > 0);
}

// ------------------------------------------------------------------ 2 quality
function adjust() {
  if (!S.sel.length) return photos();
  S.cur = Math.min(S.cur, S.sel.length - 1);
  show('adjust', `<div class="stage" id="stage"><div class="layer" id="lb"><img id="after" alt="Squeezed photo"></div><div class="layer" id="la"><img id="before" alt="Original photo"></div><div class="cut"></div><div class="grip">${ICON.grip}</div>
    <span class="chip" style="left:16px">Original</span><span class="chip" id="state" style="right:16px" role="status"></span>
    <button class="round" style="left:16px" data-do="back" aria-label="Back to photos">${ICON.back}</button><button class="round" style="right:16px" data-do="zoom" aria-label="Zoom in or out" id="zoom">1x</button>
    <input class="sr" type="range" id="cutin" min="0" max="100" value="50" aria-label="Compare original and squeezed photo"></div>
    ${S.sel.length > 1 ? `<div class="strip" id="strip">${S.sel.map((id, i) => `<button data-strip="${i}" aria-label="Photo ${i + 1}"><img src="${thumb(id)}" alt="" loading="lazy"></button>`).join('')}</div>` : ''}
    <div class="panel"><div class="read"><div class="meter wait" id="meter" role="img" aria-label="Photo quality"><svg viewBox="0 0 160 90" fill="none" aria-hidden="true"><path d="M12 82A68 68 0 0 1 79 14" stroke="#4a4e59" stroke-width="7"/><path d="M82 14A68 68 0 0 1 127 33" stroke="#8b909d" stroke-width="7"/><path d="M129.5 35A68 68 0 0 1 148 82" stroke="#fff" stroke-width="7"/><g id="needle"><path d="M80 82L28 82" stroke="#ff7a4d" stroke-width="3" stroke-linecap="round"/></g><circle cx="80" cy="82" r="6" fill="#ff7a4d"/></svg><div class="score" id="score"></div></div>
    <div class="sizes"><div><span class="dim">Before</span><span id="was"></span></div><div class="bar"></div><div><span class="dim">After</span><b id="now"></b></div><div style="height:15px;display:block"><div class="bar hot" id="bar"></div></div><span class="off" id="off"></span></div></div>
    <div><div class="row"><label for="q" class="dim">Quality setting</label><b id="qn"></b></div><div class="dial"><div class="ticks" id="ticks">${'<i></i>'.repeat(31)}</div><input type="range" id="q" min="${MINQ}" max="${MAXQ}" value="${S.q}"></div></div>
    <button class="big two" data-do="squeeze"><span>Squeeze ${count(S.sel.length)}</span><span id="total"></span></button></div>`);
  stage = new Stage($('#stage'), true); $('#q').addEventListener('input', (e) => { S.q = +e.target.value; dial(); later(); });
  $('#cutin').addEventListener('input', (e) => { stage.cut = e.target.value / 100; stage.draw(); });
  openPhoto(S.cur);
}
function openPhoto(i) {
  S.cur = i; const id = S.sel[i], k = known[id] = known[id] || { bytes: S.byId[id] ? S.byId[id].size : 0, exact: {} };
  k.ready = false; k.orig = ''; for (const q in k.exact) k.exact[q].img = '';
  document.querySelectorAll('#strip button').forEach((b, n) => { b.classList.toggle('on', n === i); if (n === i) b.scrollIntoView({ block: 'nearest', inline: 'nearest' }); });
  stage.reset(); $('#before').removeAttribute('src'); $('#after').removeAttribute('src'); $('#before').style.opacity = $('#after').style.opacity = 0;
  dial(); Native.open(id);
}
// Size and score at any setting: exact where we have measured, otherwise read off the curve.
function guess(k, q) {
  if (k.exact[q]) return { ...k.exact[q], sure: true };
  if (!k.pts) return null;
  let i = 0; while (i < k.pts.length - 2 && q > k.pts[i + 1][0]) i++;
  const [a, b] = [k.pts[i], k.pts[i + 1]], f = (q - a[0]) / (b[0] - a[0]);
  return { bytes: Math.exp(Math.log(a[1]) + f * (Math.log(b[1]) - Math.log(a[1]))) * (k.fix || 1), score: a[2] + f * (b[2] - a[2]), sure: false };
}
// The file that will be saved: the gallery JPG when it is known, otherwise judged from the .rgm size.
function real(k, q) {
  const g = guess(k, q); if (!g || !S.jpg) return g; const j = k.jpg || {};
  if (j[q]) return { ...g, bytes: j[q], sure: true, keep: j[q] >= k.bytes * .93 };
  const have = Object.keys(j).filter((x) => k.exact[x]), near = have.sort((a, b) => Math.abs(a - q) - Math.abs(b - q))[0], b = g.bytes * (near ? j[near] / k.exact[near].bytes : q < 50 ? 1.45 : 1.75);
  return { ...g, bytes: b, sure: false, keep: b >= k.bytes * .93 };
}
function dial() {
  if (S.screen !== 'adjust') return;
  const id = S.sel[S.cur], k = known[id], g = real(k, S.q), was = k.bytes;
  $('#qn').textContent = S.q; document.querySelectorAll('#ticks i').forEach((t, n) => t.classList.toggle('lit', MINQ + n * 2 <= S.q));
  $('#was').textContent = was ? size(was) : ''; $('#meter').classList.toggle('wait', !g);
  if (!g) { $('#score').textContent = 'Measuring…'; $('#now').textContent = ''; $('#off').textContent = ''; $('#bar').style.width = '0'; }
  else {
    const keep = g.keep || g.bytes >= was, sc = keep ? 100 : Math.max(0, Math.min(100, Math.round(g.score))), about = g.sure || keep ? '' : 'about ';
    $('#needle').style.transform = `rotate(${Math.max(0, Math.min(180, (sc - 40) * 3))}deg)`;
    $('#score').innerHTML = `<b>${sc}</b>${word(sc)}`; $('#meter').setAttribute('aria-label', `Photo quality ${sc} out of 100, ${word(sc)}`);
    $('#now').textContent = about + size(keep ? was : g.bytes); $('#bar').style.width = Math.max(2, Math.min(100, 100 * g.bytes / was)) + '%';
    $('#off').textContent = keep ? 'Original kept' : smaller(was, g.bytes) + '% smaller';
  }
  const e = k.exact[S.q], keepNow = e && g && g.sure && (g.keep || g.bytes >= was);
  $('#state').textContent = !k.ready ? 'Opening…' : e && e.img ? (keepNow ? 'Original kept' : 'Squeezed') : 'Squeezing…';
  const want = e && e.img ? (keepNow ? k.orig : e.img) : ''; if (want) stage.set('#after', want);
  // total for all chosen photos: measured ones exactly, the rest from the average so far
  const sum = estimate(), m = sum > 0;
  $('#total').textContent = m ? (S.sel.length > 1 || !(g && g.sure) ? 'about ' : '') + size(sum) : '';
}
function estimate() {
  let r = 0, m = 0; for (const x of S.sel) { const kx = known[x], gx = kx && kx.bytes && real(kx, S.q); if (gx) { r += Math.min(1, gx.bytes / kx.bytes); m++; } }
  return !m ? 0 : S.sel.reduce((a, x) => { const kx = known[x], gx = kx && kx.bytes && real(kx, S.q), o = S.byId[x] ? S.byId[x].size : 0; return a + (gx ? Math.min(kx.bytes, gx.bytes) : o * (m ? r / m : 0)); }, 0);
}
let laterTimer = 0;
function later(ms = 350) { clearTimeout(laterTimer); laterTimer = setTimeout(() => { if (S.screen !== 'adjust') return; const id = S.sel[S.cur], k = known[id]; if (k.ready && !(k.exact[S.q] && k.exact[S.q].img)) Native.attempt(id, S.q); }, ms); }

// ------------------------------------------------------------------ photo stage: compare line, pinch, pan
let stage = null;
class Stage {
  constructor(el, compare) {
    this.el = el; this.compare = compare; this.cut = .5; this.p = new Map(); this.w = this.h = 0; this.reset();
    el.addEventListener('pointerdown', (e) => this.down(e)); el.addEventListener('pointermove', (e) => this.move(e));
    for (const n of ['pointerup', 'pointercancel']) el.addEventListener(n, (e) => this.up(e));
  }
  reset() { this.z = 1; this.x = this.y = .5; this.draw && this.draw(); }           // x,y: which point of the photo is in the middle
  sizeOf(w, h) { this.w = w; this.h = h; this.draw(); }
  set(sel, name) { const i = $(sel, this.el); if (!i || i.dataset.name === name) return; const n = new Image(); i.dataset.name = name; n.onload = () => { if (i.dataset.name !== name) return; i.src = n.src; i.style.opacity = 1; }; n.src = pic(name); }
  scale() { return Math.max(this.el.clientWidth / this.w, this.el.clientHeight / this.h) * this.z; }
  draw() {
    const W = this.el.clientWidth, H = this.el.clientHeight;
    if (this.w) {
      const k = this.scale(), w = this.w * k, h = this.h * k, lim = (c, full, box) => Math.max(box / 2 / full, Math.min(1 - box / 2 / full, c));
      this.x = lim(this.x, w, W); this.y = lim(this.y, h, H);
      const t = `translate(${W / 2 - this.x * w}px,${H / 2 - this.y * h}px)`;
      for (const i of this.el.querySelectorAll('.layer img')) { i.style.width = w + 'px'; i.style.height = h + 'px'; i.style.transform = t; }
    }
    const zb = $('#zoom'); if (zb) zb.textContent = (this.z < 1.05 ? '1' : this.z.toFixed(1).replace('.0', '')) + 'x';
    if (this.compare) { const c = this.cut * W; $('#la', this.el).style.width = c + 'px'; $('.cut', this.el).style.left = $('.grip', this.el).style.left = c + 'px'; }
  }
  zoomTo(z, px, py) {                                       // keep the photo point under px,py still
    const W = this.el.clientWidth, H = this.el.clientHeight; if (!this.w) return;
    let k = this.scale(); const ix = this.x + (px - W / 2) / (this.w * k), iy = this.y + (py - H / 2) / (this.h * k);
    this.z = Math.max(1, Math.min(10, z)); k = this.scale(); this.x = ix - (px - W / 2) / (this.w * k); this.y = iy - (py - H / 2) / (this.h * k); this.draw();
  }
  down(e) {
    if (e.target.closest('button')) return; const r = this.el.getBoundingClientRect(), x = e.clientX - r.left, y = e.clientY - r.top;
    try { this.el.setPointerCapture(e.pointerId); } catch (x) { }
    this.p.set(e.pointerId, [x, y]); this.moved = this.p.size > 1; this.start = [x, y];
    this.mode = this.p.size > 1 ? 'pinch' : this.compare && (this.z < 1.05 || Math.abs(x - this.cut * r.width) < 34) ? 'cut' : 'pan';
  }
  move(e) {
    const o = this.p.get(e.pointerId); if (!o) return; const r = this.el.getBoundingClientRect(), n = [e.clientX - r.left, e.clientY - r.top];
    if (Math.hypot(n[0] - this.start[0], n[1] - this.start[1]) > 6) this.moved = true;
    if (this.mode === 'pinch' && this.p.size > 1) {
      const a = [...this.p.values()], d0 = Math.hypot(a[0][0] - a[1][0], a[0][1] - a[1][1]), m0 = [(a[0][0] + a[1][0]) / 2, (a[0][1] + a[1][1]) / 2]; this.p.set(e.pointerId, n);
      const b = [...this.p.values()], d1 = Math.hypot(b[0][0] - b[1][0], b[0][1] - b[1][1]), m1 = [(b[0][0] + b[1][0]) / 2, (b[0][1] + b[1][1]) / 2];
      this.pan(m1[0] - m0[0], m1[1] - m0[1]); this.zoomTo(this.z * d1 / Math.max(1, d0), m1[0], m1[1]); return;
    }
    this.p.set(e.pointerId, n); if (!this.moved) return;
    if (this.mode === 'cut') { this.cut = Math.max(0, Math.min(1, n[0] / r.width)); this.draw(); } else if (this.mode === 'pan') this.pan(n[0] - o[0], n[1] - o[1]);
  }
  pan(dx, dy) { if (!this.w) return; const k = this.scale(); this.x -= dx / (this.w * k); this.y -= dy / (this.h * k); this.draw(); }
  up(e) {
    if (!this.p.delete(e.pointerId)) return; if (this.p.size) { this.mode = 'pan'; return; }
    if (!this.moved && e.type === 'pointerup') { const t = Date.now(); if (t - (this.last || 0) < 320) { this.toggle(...this.start); this.last = 0; } else this.last = t; }
  }
  toggle(x = this.el.clientWidth / 2, y = this.el.clientHeight / 2) { this.z > 1.05 ? this.zoomTo(1, x, y) : this.zoomTo(4, x, y); }
}

// ------------------------------------------------------------------ 3 squeezing, 4 done
function go(mode) { S.mode = mode; sheet.hidden = true; squeezing(); }
function squeezing() {
  S.results = []; S.swapped = new Set(); S.swapping = 0; S.moved = 0;
  show('squeezing', `<div class="screen pad"><span id="step" role="status" style="font-size:15px;font-weight:600;line-height:32px">Starting…</span><div class="work"><img id="workimg" alt=""></div><div class="num"><b id="snum">0</b><span id="sunit">KB smaller so far</span></div><div class="prog"><i id="pbar"></i></div><button class="big ghost" data-do="stop">Stop</button><span class="note">Keep the app open until this finishes</span></div>`);
  S.left = ''; Native.squeeze(S.sel.join(','), S.q, S.mode);
}
const saved = () => S.results.reduce((a, r) => a + (r.failed ? 0 : r.was - r.now), 0);
const split = (b) => { const [n, u] = size(b).split(' '); return [b ? (u === 'MB' ? (b / 1e6).toFixed(1) : n) : '0', u]; };
const can = () => S.results.filter((r) => r.can).map((r) => r.lib);
// originals are replaced in small groups while the rest is still being squeezed, so nothing is lost when the app is closed halfway
function swap(all) {
  if (!S.move || S.swapping) return; const l = can().filter((i) => !S.swapped.has(i)); if (!l.length || !all && (!S.managed || l.length < 10)) return;
  l.forEach((i) => S.swapped.add(i)); S.swapping = l.length; Native.replace(l.join(','));
}
function ending() { S.left = S.move && can().length ? 'asking' : ''; done(); swap(true); settled(); }
function settled(no) {
  if (S.screen === 'squeezing') { if (!no) swap(false); return; }
  if (S.left !== 'asking' || S.swapping) return; if (!no) { swap(true); if (S.swapping) return; }
  S.left = no ? 'kept' : S.moved ? 'gone' : ''; if (S.screen === 'done') done(); Native.list();
}
function done() {
  const ok = S.results.filter((r) => !r.failed), bad = S.results.length - ok.length, was = ok.reduce((a, r) => a + r.was, 0), now = ok.reduce((a, r) => a + r.now, 0), [n, u] = split(was - now), some = ok.some((r) => r.lib), jpg = S.mode === 'jpg', stay = ok.filter((r) => r.lib).length - can().length;
  const where = jpg ? `New photos are in ${IOS ? 'the Photos app' : 'your gallery'}, with date and place.` : `Saved in ${IOS ? 'the Files app, under RGBMix' : 'Download/RGBMix'}, with date and place inside.`;
  const note = S.left === 'gone' ? IOS ? `${where} To free the space now, empty Recently Deleted in Photos.` : `${where} They replaced the originals.` : S.left === 'kept' ? 'Both versions are on your phone, because the originals were not replaced.' : S.left === 'asking' ? 'Replacing the originals…' : !S.move ? `${where} Your originals are still there.` : some ? 'These photos came from another app, so their originals stay.' : 'Nothing was replaced.';
  show('done', `<div class="screen pad"><div class="row" style="align-items:center"><span style="font-size:15px;font-weight:600">${count(ok.filter((r) => r.lib).length)} squeezed${bad ? ', ' + bad + ' skipped' : ''}</span><button class="round" style="position:static;background:var(--card)" data-do="library" aria-label="Close">${ICON.close}</button></div>
    <div class="num xl"><b>${n}</b>${u} smaller</div>
    <div><div class="sum"><div><span class="dim">Before</span><span>${size(was)}</span></div><div class="bar"></div></div><div class="sum"><div><span class="dim">After</span><b style="font-weight:600">${size(now)}</b></div><div class="bar" style="background:var(--hot);width:${was ? Math.max(1, 100 * now / was) : 0}%"></div></div></div>
    <div class="res">${S.results.map((r) => `<button ${r.lib ? `data-view="${r.lib}"` : 'disabled'} aria-label="${r.failed ? 'Skipped photo' : size(r.now)}"><img src="${r.lib ? libThumb(r.lib) : thumb(r.id)}" alt="" loading="lazy"><b>${r.failed ? 'Skipped' : size(r.now)}</b><span>${r.failed ? (r.failed === 'toobig' ? 'Too large' : r.failed === 'unreadable' ? 'Unreadable' : r.failed === 'missing' ? 'Not found' : 'Failed') : r.kept ? LEAVE[r.why] || 'Kept' : '-' + smaller(r.was, r.now) + '%'}</span></button>`).join('')}</div>
    ${S.left === 'kept' ? '<button class="big" data-do="remove">Replace originals</button>' : ''}<div class="pair"><button class="big ${S.left === 'kept' ? 'ghost' : ''}" data-do="sharedone" ${some ? '' : 'disabled'}>Share</button><button class="big ghost" data-do="again">More photos</button></div><span class="note" role="status">${note}${S.left && S.left !== 'asking' && stay > 0 ? ` ${count(stay, 'original')} from another app stayed.` : ''}</span></div>`);
}

// ------------------------------------------------------------------ 5 squeezed, 6 one photo
function library() {
  const l = S.lib, total = l.reduce((a, i) => a + i.now, 0);
  show('library', `<div class="head"><span><h1>Squeezed</h1><span class="dim" style="font-size:14px;line-height:18px">${l.length ? count(l.length) + ', ' + size(total) : ''}</span></span><button data-do="adopt" style="white-space:nowrap">Add files</button></div>` + (l.length ? `<div class="grid">${l.map((i) => `<button class="cell" data-view="${i.id}" aria-label="${esc(i.name)}"><img src="${libThumb(i.id)}" alt="" loading="lazy"><span class="tag" style="font-weight:600">${size(i.now)}</span>${i.was ? `<span class="tag r">-${smaller(i.was, i.now)}%</span>` : ''}</button>`).join('')}</div>` : '<div class="empty"><p>Nothing squeezed yet. Choose some photos to make them smaller.</p><button class="big" data-do="photos">Choose photos</button></div>') + tabs('library'));
}
function view(id) {
  const f = id === 'foreign' ? S.foreign : null, i = f || S.lib.find((x) => x.id === id); if (!i) return library();
  S.viewId = id; const at = S.lib.indexOf(i);
  show('view', `<div class="stage" id="stage"><div class="layer"><img id="only" alt="${esc(i.name)}" style="opacity:0"></div><button class="round" style="left:16px" data-do="back" aria-label="Back">${ICON.back}</button><button class="round" style="right:16px" data-do="zoom" aria-label="Zoom in or out" id="zoom">1x</button><span class="chip" id="state" style="right:16px" role="status">Opening…</span></div>
    <div class="info"><div class="l"><div><b>${size(f ? f.bytes : i.now)}</b><span class="dim">${f ? esc(f.name) : (i.was ? `was ${size(i.was)}, ${smaller(i.was, i.now)}% smaller` : esc(i.name))}</span></div>${f || !i.score ? '' : `<div class="r"><b>${i.score} of 100</b><span class="dim">${word(i.score)}</span></div>`}</div>
    <div class="${at >= 0 && S.lib.length > 1 ? 'pair' : ''}">${at >= 0 && S.lib.length > 1 ? '<button class="big ghost" data-do="next">Next photo</button>' : ''}<button class="big" data-do="shareone">Share</button></div></div>`);
  stage = new Stage($('#stage'), false); if (!f) Native.view(id);
}

// ------------------------------------------------------------------ 7 share
let shareIds = '';
function share(ids) {
  if (!ids) return; shareIds = ids; const kinds = ids.split(',').map((i) => (S.lib.find((x) => x.id === i) || S.results.find((x) => x.lib === i) || {}).kind); sheet.hidden = false;
  if (kinds.every((k) => k === 'jpg')) return ACT.jpg();                    // already a JPG
  const one = !ids.includes(',') && kinds[0] !== 'jpg', all = kinds.every((k) => k !== 'jpg');
  sheet.innerHTML = '<div class="pane" role="dialog" aria-label="Share as"><h2>Share as</h2><button class="pick w" data-do="jpg"><b>JPG</b>Opens in any app, without date and place</button>' + (all ? '<button class="pick" data-do="rgm"><b>RGM</b>Smaller file with date and place, opens in RGBMix only</button>' : '') + (one ? '<button class="pick" data-do="togallery"><b>' + (IOS ? 'Save to Photos' : 'Save to gallery') + '</b>A JPG with date and place</button>' : '') + '<button class="no" data-do="noshare">Cancel</button></div>';
  if (ids === 'foreign' && $('[data-do=rgm]', sheet)) $('[data-do=rgm]', sheet).remove();
}

// ------------------------------------------------------------------ taps
const ACT = {
  onward: () => welcome(S.page + 1), prior: () => welcome(S.page - 1), agree: () => { if (!$('#tick').checked) return; Native.agree(); S.agreed = true; photos(); Native.list(); if (S.access !== 'some') Native.allow(); }, settings,
  setmove: () => { S.move = !S.move; Native.setting('move', S.move); settings(); }, setjpg: () => { S.jpg = !S.jpg; Native.setting('jpg', S.jpg); settings(); }, manage: () => { sheet.hidden = true; Native.manage(); }, remove: () => { S.left = 'asking'; S.swapped = new Set(); done(); swap(true); }, adopt: () => Native.adopt(), togallery: () => { sheet.innerHTML = '<div class="pane"><h2 id="prep" role="status">Saving…</h2><button class="no" data-do="noshare">Cancel</button></div>'; Native.toGallery(shareIds); },
  allow: () => { Native.allow(); }, pick: () => Native.pick(), photos: () => { S.screen === 'photos' ? 0 : home(); }, library: () => { library(); Native.list(); },
  all: () => { S.sel = S.sel.length ? [] : S.photos.map((p) => p.id); const on = new Set(S.sel); document.querySelectorAll('.cell').forEach((c) => { const y = on.has(c.dataset.photo); c.classList.toggle('on', y); c.setAttribute('aria-pressed', y); }); picked(); },
  adjust: () => { S.cur = 0; adjust(); }, back: () => App.back(), zoom: () => stage && stage.toggle(), squeeze: () => go(S.jpg ? 'jpg' : 'rgm'), stop: () => { Native.cancel(); S.results.length ? ending() : adjust(); Native.list(); },
  again: () => { S.sel = []; home(); }, sharedone: () => share(S.results.filter((r) => r.lib).map((r) => r.lib).join(',')), shareone: () => share(S.viewId),
  next: () => { const i = S.lib.findIndex((x) => x.id === S.viewId); view(S.lib[(i + 1) % S.lib.length].id); },
  jpg: () => { sheet.innerHTML = '<div class="pane"><h2 id="prep" role="status">Making JPG copies…</h2><button class="no" data-do="noshare">Cancel</button></div>'; Native.share(shareIds, true); }, rgm: () => Native.share(shareIds, false),
  noshare: () => { if ($('#prep')) Native.cancel(); sheet.hidden = true; }
};
function home() { Native.cancel(); photos(); }
document.addEventListener('click', (e) => {
  if (e.target === sheet) return ACT.noshare();
  const b = e.target.closest('button'); if (!b || b.disabled) return; const d = b.dataset;
  if (d.photo !== undefined) { const i = S.sel.indexOf(d.photo); i < 0 ? S.sel.push(d.photo) : S.sel.splice(i, 1); b.classList.toggle('on', i < 0); b.setAttribute('aria-pressed', i < 0); picked(); }
  else if (d.strip !== undefined) { if (+d.strip !== S.cur) openPhoto(+d.strip); } else if (d.view) { S.from = S.screen === 'done' ? 'done' : 'library'; view(d.view); } else if (ACT[d.do]) ACT[d.do]();
});
document.addEventListener('error', (e) => { if (e.target.tagName === 'IMG') e.target.style.visibility = 'hidden'; }, true);   // no broken-picture marks
addEventListener('resize', () => stage && stage.draw());

// ------------------------------------------------------------------ answers from the phone
const ON = {
  start: (m) => {
    document.documentElement.style.setProperty('--top', m.top + 'px'); S.access = m.access; const first = !S.screen, was = S.jpg;
    for (const k of ['agreed', 'move', 'jpg', 'managed', 'manageable']) S[k] = !!m[k];
    if (!S.agreed) { if (S.screen !== 'welcome') welcome(0); } else if (first) { photos(); Native.list(); } else if (S.screen === 'settings') settings();
    if (S.screen === 'adjust' && was !== S.jpg) dial();
  },
  jpg: (m) => { const k = known[m.id]; if (!k) return; (k.jpg = k.jpg || {})[m.q] = m.bytes; dial(); },
  photos: (m) => { S.access = m.access; S.photos = m.items; for (const p of m.items) S.byId[p.id] = p; S.sel = S.sel.filter((id) => S.byId[id]); if (S.agreed && (!S.screen || S.screen === 'photos')) photos(); manageSheet(); },
  sizes: (m) => { for (const [id, b] of Object.entries(m.of)) if (S.byId[id]) S.byId[id].size = b; if (S.screen !== 'photos') return; document.querySelectorAll('.cell').forEach((c) => { const b = m.of[c.dataset.photo], t = $('.tag', c); if (b) { t.textContent = size(b); t.hidden = false; } }); picked(); },
  picked: (m) => { for (const p of m.items) { S.byId[p.id] = p; delete known[p.id]; } S.sel = m.items.map((p) => p.id); S.cur = 0; if (S.sel.length) { sheet.hidden = true; adjust(); } },
  opened: (m) => { const k = known[m.id]; if (S.screen !== 'adjust' || S.sel[S.cur] !== m.id) return; k.bytes = m.bytes; k.ready = true; k.orig = m.img; stage.sizeOf(m.w, m.h); stage.set('#before', m.img); $('#after').dataset.name = ''; stage.set('#after', m.img); dial(); },
  curve: (m) => { const k = known[m.id]; if (!k) return; k.pts = m.pts.split(',').map((x) => x.split(':').map(Number)); fix(k); dial(); later(0); },
  exact: (m) => { const k = known[m.id]; if (!k) return; k.exact[m.q] = { bytes: m.bytes, score: m.score, img: m.img }; const all = Object.keys(k.exact).filter((q) => k.exact[q].img); if (all.length > 2) for (const q of all) if (+q !== m.q && +q !== S.q) k.exact[q].img = ''; fix(k, m); dial(); later(60); },
  working: (m) => { if (S.screen !== 'squeezing') return; $('#step').textContent = `Squeezing ${Math.min(m.n, S.results.length + 1)} of ${m.n}`; $('#workimg').style.visibility = ''; $('#workimg').src = thumb(m.id); $('#pbar').style.width = 100 * (S.results.length + .3) / m.n + '%'; S.total = m.n; },
  saved: (m) => { if (S.screen !== 'squeezing') return; if (m.kept && !m.was && S.byId[m.id]) m.was = m.now = S.byId[m.id].size; S.results.push(m); const [n, u] = split(saved()); $('#snum').textContent = n; $('#sunit').textContent = u + ' smaller so far'; $('#pbar').style.width = 100 * S.results.length / (S.total || 1) + '%'; swap(false); if (S.total > S.results.length) $('#step').textContent = `Squeezing ${S.results.length + 1} of ${S.total}`; },
  finished: () => { S.results.sort((a, b) => a.i - b.i); if (S.screen === 'squeezing') ending(); Native.list(); },
  library: (m) => { S.lib = m.items; if (S.screen === 'library') library(); },
  foreign: (m) => { S.foreign = m; S.from = 'library'; view('foreign'); },
  viewed: (m) => { if (S.screen !== 'view' || S.viewId !== m.id) return; stage.sizeOf(m.w, m.h); stage.set('#only', m.img); $('#state').hidden = true; },
  missing: () => { toast('That file was moved or deleted, so it was taken off the list.'); if (S.screen === 'view') { S.screen = 'library'; } },
  preparing: (m) => { const p = $('#prep'); if (p && m.n > 1) p.textContent = `Making JPG copies, ${m.i + 1} of ${m.n}`; },
  replaced: (m) => { S.moved = (S.moved || 0) + m.n; S.swapping = 0; settled(); },
  notreplaced: () => { S.swapping = 0; settled(true); },
  ingallery: () => { sheet.hidden = true; toast(IOS ? 'Saved to Photos.' : 'Saved to your gallery.'); },
  adopted: (m) => toast(m.n ? `Added ${count(m.n)}.` : 'No new RGBMix files in that selection.'),
  shared: () => { sheet.hidden = true; },
  error: (m) => { sheet.hidden = true; toast(WHY[m.why] || WHY.failed); if (S.screen === 'squeezing') { S.results.length ? ending() : adjust(); Native.list(); } else if (S.screen === 'adjust') { const id = S.sel[S.cur]; if (known[id] && !known[id].ready) { S.sel.splice(S.cur, 1); S.sel.length ? adjust() : photos(); } } else if (S.screen === 'view') { library(); } }
};
// once one setting is measured for real, shift the whole estimate to match it
function fix(k, m) { const q = m ? m.q : Object.keys(k.exact)[0]; if (!q || !k.pts) return; const e = k.exact[q]; delete k.exact[q]; k.fix = 1; const g = guess(k, +q); k.exact[q] = e; k.fix = Math.max(.5, Math.min(2, e.bytes / g.bytes)); }
window.App = {
  on(m) { const f = ON[m.on]; if (f) f(m); },
  back() {                                                  // returns false when the app should close
    if (!sheet.hidden) { ACT.noshare(); return true; }
    if (S.screen === 'welcome') { if (S.page > 0) { welcome(S.page - 1); return true; } return false; } if (S.screen === 'settings') { home(); return true; }
    if (S.screen === 'adjust') { home(); return true; } if (S.screen === 'squeezing') { ACT.stop(); return true; }
    if (S.screen === 'view') { Native.cancel(); S.from === 'done' ? done() : library(); return true; }
    if (S.screen === 'done') { ACT.again(); return true; } if (S.screen === 'library') { home(); return true; }
    if (S.sel.length) { ACT.all(); return true; } return false;
  }
};
if (window.Native) Native.ready();
