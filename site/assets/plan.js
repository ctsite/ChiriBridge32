// SPDX-License-Identifier: GPL-3.0-or-later
//
// The floor plan on the first page: tap a room and the robot drives there
// and takes its dust away, one room after the other, as on a real bridge.
(function () {
  'use strict';
  var svg = document.getElementById('plan'), tell = document.getElementById('tell');
  if (!svg || !svg.getPointAtLength && !window.SVGPathElement) return;
  var data = JSON.parse(svg.getAttribute('data-plan')), text = JSON.parse(tell.getAttribute('data-text'));
  var wipe = document.getElementById('wipe'), tracks = document.getElementById('tracks'), bot = document.getElementById('bot');
  var hits = [].slice.call(svg.querySelectorAll('.hit')), calm = matchMedia('(prefers-reduced-motion: reduce)');
  var queue = [], at = 0, pos = data.dock.slice(), run = null, made = {}, SPEED = 700, STEP = 24, EDGE = 21;

  // Up and down (or across) the room, a robot's width at a time.
  function lanes(room) {
    var b = data.rooms[room].box, x0 = b[0] + EDGE, y0 = b[1] + EDGE, x1 = b[2] - EDGE, y1 = b[3] - EDGE, up = data.rooms[room].up;
    var a0 = up ? x0 : y0, a1 = up ? x1 : y1, n = Math.max(1, Math.round((a1 - a0) / STEP)), out = [], i, a;
    for (i = 0; i <= n; i++) {
      a = a0 + (a1 - a0) * i / n;
      var s = up ? [a, i % 2 ? y1 : y0] : [i % 2 ? x1 : x0, a], e = up ? [a, i % 2 ? y0 : y1] : [i % 2 ? x0 : x1, a];
      out.push(s, e);
    }
    // From the end that is nearer.
    var l = out[out.length - 1], d = function (p) { return Math.hypot(p[0] - pos[0], p[1] - pos[1]); };
    return d(l) < d(out[0]) ? out.reverse() : out;
  }
  // Through the doors: every room hangs on another, up to the first.
  function way(from, to) {
    var up = [], down = [], r = from, seen = {};
    for (; r != null; r = data.rooms[r].by) seen[r] = up.length, up.push(r);
    for (r = to; !(r in seen); r = data.rooms[r].by) down.unshift(r);
    var out = [];
    up.slice(0, seen[r]).forEach(function (x) { out = out.concat(data.rooms[x].door); });
    down.forEach(function (x) { out = out.concat(data.rooms[x].door.slice().reverse()); });
    return out;
  }
  function d(points) { return 'M' + points.map(function (p) { return p.map(Math.round).join(' '); }).join('L'); }
  function path(cls, points, into) {
    var p = document.createElementNS('http://www.w3.org/2000/svg', 'path');
    if (cls) p.setAttribute('class', cls);
    p.setAttribute('d', d(points));
    into.appendChild(p);
    return p;
  }
  function place(x, y, turn) { bot.setAttribute('transform', 'translate(' + x.toFixed(1) + ' ' + y.toFixed(1) + ') rotate(' + turn.toFixed(0) + ')'); }
  function say(k, room) { tell.textContent = text[k].replace('{room}', room == null ? '' : text.rooms[room]); }
  function numbers() {
    hits.forEach(function (h) {
      var n = queue.indexOf(+h.getAttribute('data-room')) + 1;
      h.classList.toggle('on', n > 0);
      h.querySelector('.no text').textContent = n || '';
    });
  }

  // One leg: driving somewhere (room null) or cleaning a room.
  function leg(points, room, then) {
    var p = path('', points, svg.querySelector('defs')), len = p.getTotalLength(), parts = [], began = 0, last = 0;
    if (room != null) {
      (made[room] || []).forEach(function (x) { x.remove(); });
      parts = made[room] = [path('', points, wipe), path('trk sw', points, tracks), path('trk ln', points, tracks)];
      parts.forEach(function (x) { x.style.strokeDasharray = len; x.style.strokeDashoffset = len; });
    }
    function show(done) {
      var a = p.getPointAtLength(done), b = p.getPointAtLength(Math.max(0, done - 3));
      if (done > 0) last = Math.atan2(a.y - b.y, a.x - b.x) * 180 / Math.PI;
      place(a.x, a.y, last);
      parts.forEach(function (x) { x.style.strokeDashoffset = len - done; });
    }
    function step(now) {
      if (!began) began = now;
      var done = Math.min(len, (now - began) / 1000 * SPEED * (room == null ? 1.15 : 1));
      show(done);
      if (done < len) { requestAnimationFrame(step); return; }
      p.remove();
      pos = points[points.length - 1];
      then();
    }
    if (calm.matches) began = -1e9;
    requestAnimationFrame(step);
  }
  function next() {
    var room = queue[0];
    if (room == null) {
      if (run === 'home') { run = null; say('hint'); return; }
      run = 'home';
      say('back');
      leg([pos].concat(way(at, 0), [[data.dock[0], data.dock[1] - 60], data.dock]), null, function () { at = 0; if (queue.length) { run = null; } next(); });
      return;
    }
    run = 'room';
    say('way', room);
    var l = lanes(room);
    leg([pos].concat(way(at, room), [l[0]]), null, function () {
      at = room;
      say('on', room);
      leg(l, room, function () { queue.shift(); numbers(); next(); });
    });
  }
  function tap(room) {
    var i = queue.indexOf(room);
    // The one under way stays; another tap takes back one that waits.
    if (i > 0) queue.splice(i, 1); else if (i < 0) queue.push(room);
    numbers();
    if (!run) next();
  }
  hits.forEach(function (h) {
    var room = +h.getAttribute('data-room');
    h.addEventListener('click', function () { tap(room); });
    h.addEventListener('keydown', function (e) { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); tap(room); } });
  });

  // A phone has room for one side of the home only.
  var small = matchMedia('(max-width: 1020px)');
  function fit() { svg.setAttribute('viewBox', small.matches ? data.near : data.all); }
  small.addEventListener('change', fit);
  fit();
  place(pos[0], pos[1], -90);
  say('hint');

  // It shows once what a tap does.
  new IntersectionObserver(function (e, o) {
    if (!e[0].isIntersecting) return;
    o.disconnect();
    setTimeout(function () { if (!run && !queue.length) tap(data.first); }, 700);
  }, {threshold: .5}).observe(svg);
})();
