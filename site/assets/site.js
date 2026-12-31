// SPDX-License-Identifier: GPL-3.0-or-later
(function () {
  // Does nothing unless analytics.js has a yes. Every event is on the privacy
  // page (pv_site_ga in i18n/site.json).
  function track(name, params) { if (window.chbTrack) window.chbTrack(name, params); }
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
  ['click', 'auxclick'].forEach(function (type) {
    document.addEventListener(type, function (e) {
      var a = e.button < 2 && e.target.closest('a[href]');
      if (!a || a.host === location.host) return;
      var kind = a.host === 'github.com' ? 'github' : a.closest('#support,.tip') ? 'support' : /\.ctsite\.cc$/.test(a.host) ? 'project' : '';
      if (kind) track('link_click', {link_kind: kind, link_host: a.host});
    });
  });
  // ESP Web Tools puts its dialog at the end of the page. Only that it started
  // and how it ended is of interest.
  if (document.getElementById('install')) {
    new MutationObserver(function (all) {
      all.forEach(function (m) {
        m.addedNodes.forEach(function (el) {
          if (el.localName !== 'ewt-install-dialog') return;
          var last, timer = setInterval(function () {
            var s = el._installState, state = s && s.state;
            if (state !== last) {
              if (state && !last) track('install_start');
              if (state === 'finished') track('install_done');
              if (state === 'error') track('install_fail', {fail_reason: String(s.details && s.details.error || 'unknown')});
              last = state;
            }
            if (!el.isConnected) clearInterval(timer);
          }, 500);
        });
      });
    }).observe(document.body, {childList: true});
  }
  window.addEventListener('load', function () {
    var box = document.getElementById('install');
    if (box && (!window.customElements || !customElements.get('esp-web-install-button'))) box.classList.add('failed');
  });
})();
