// SPDX-License-Identifier: GPL-3.0-or-later
(function () {
  // A language picked here is kept, so the first page stops choosing.
  document.querySelectorAll('[data-lang]').forEach(function (a) {
    a.addEventListener('click', function () {
      try { localStorage.setItem('lang', a.dataset.lang); } catch (e) { /* not kept */ }
    });
  });
  // The demo is a page of its own with robots at work, so it waits until
  // somebody comes near; a browser's own lazy loading begins too far off. On a
  // small screen its frame isn't shown and never filled.
  var demo = document.querySelector('.try iframe');
  if (demo) {
    var near = new IntersectionObserver(function (seen) {
      if (!seen.some(function (s) { return s.isIntersecting; })) return;
      near.disconnect();
      demo.src = demo.dataset.src;
    }, {rootMargin: '400px'});
    near.observe(demo);
    // It begins anew when its frame does.
    var again = document.querySelector('[data-reset]');
    again.hidden = false;
    again.addEventListener('click', function () {
      var next = demo.cloneNode();
      next.src = demo.dataset.src;
      demo.replaceWith(next);
      demo = next;
    });
  }
  window.addEventListener('load', function () {
    var box = document.getElementById('install');
    if (box && (!window.customElements || !customElements.get('esp-web-install-button'))) box.classList.add('failed');
  });
})();
