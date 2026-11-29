// Shared helpers for every ModBee MPPT page.
// Any element with data-help="..." gets a ? button that opens the explanation below it.
function mbAddHelp(root) {
  (root || document).querySelectorAll('[data-help]').forEach(function (h) {
    if (h.querySelector('.q')) return;
    var btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'q';
    btn.textContent = '?';
    btn.setAttribute('aria-label', 'What is this?');
    btn.setAttribute('aria-expanded', 'false');
    var box = document.createElement('div');
    box.className = 'help';
    box.hidden = true;
    box.textContent = h.getAttribute('data-help');
    btn.onclick = function () {
      box.hidden = !box.hidden;
      btn.setAttribute('aria-expanded', String(!box.hidden));
    };
    h.appendChild(btn);
    h.insertAdjacentElement('afterend', box);
  });
}
document.addEventListener('DOMContentLoaded', function () { mbAddHelp(); });
