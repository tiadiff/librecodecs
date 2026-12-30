const cards = Array.from(document.querySelectorAll('main a'));
const dialog = document.querySelector('dialog');
const viewport = dialog.querySelector('.viewport');
const photo = document.querySelector('#photo');
const zoom = document.querySelector('#zoom');
let current = 0;
let touchStart = null;

function setZoom(active, x = 0.5, y = 0.5) {
  const card = cards[current];
  const width = Number(card.dataset.width);
  const height = Number(card.dataset.height);
  const style = getComputedStyle(viewport);
  const availableWidth = viewport.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
  const availableHeight = viewport.clientHeight - parseFloat(style.paddingTop) - parseFloat(style.paddingBottom);
  const scale = Math.min(availableWidth / width, availableHeight / height, 2);
  const factor = active ? Math.max(1, scale * 2) : scale;
  dialog.classList.toggle('zoomed', active);
  zoom.setAttribute('aria-pressed', String(active));
  photo.style.width = `${width * factor}px`;
  photo.style.height = `${height * factor}px`;
  viewport.scrollLeft = active ? photo.clientWidth * x - viewport.clientWidth / 2 : 0;
  viewport.scrollTop = active ? photo.clientHeight * y - viewport.clientHeight / 2 : 0;
}

function show(index) {
  current = (index + cards.length) % cards.length;
  const card = cards[current];
  dialog.setAttribute('aria-label', card.getAttribute('aria-label'));
  photo.alt = card.querySelector('img').alt;
  photo.src = card.href;
  if (!dialog.open) dialog.showModal();
  dialog.classList.remove('zoomed');
  setZoom(false);
}

function go(index) {
  const wasOpen = dialog.open;
  show(index);
  const hash = '#' + cards[current].dataset.slide;
  if (wasOpen) history.replaceState(history.state, '', hash);
  else history.pushState({fromGrid: true}, '', hash);
}

// Open the matching slide when following a thumbnail from GitHub.
function readLocation() {
  const index = cards.findIndex(card => '#' + card.dataset.slide === location.hash);
  if (index !== -1) show(index);
  else if (dialog.open) dialog.close();
}

if (typeof dialog.showModal === 'function') {
  for (const [index, card] of cards.entries()) {
    card.addEventListener('click', event => {
      if (event.altKey || event.ctrlKey || event.metaKey || event.shiftKey) return;
      event.preventDefault();
      go(index);
    });
  }
  window.addEventListener('hashchange', readLocation);
  readLocation();
}

document.querySelector('#prev').onclick = () => go(current - 1);
document.querySelector('#next').onclick = () => go(current + 1);
document.querySelector('#close').onclick = () => dialog.close();
zoom.onclick = () => setZoom(!dialog.classList.contains('zoomed'));

viewport.addEventListener('click', event => {
  if (event.target === viewport) return dialog.close();
  const rect = photo.getBoundingClientRect();
  setZoom(!dialog.classList.contains('zoomed'),
    (event.clientX - rect.left) / rect.width, (event.clientY - rect.top) / rect.height);
});

dialog.addEventListener('keydown', event => {
  if (event.ctrlKey || event.metaKey || event.altKey) return;
  switch (event.key) {
    case 'ArrowLeft':
      go(current - 1);
      break;
    case 'ArrowRight':
      go(current + 1);
      break;
    case '+':
    case '=':
      setZoom(true);
      break;
    case '-':
      setZoom(false);
      break;
    default:
      return;
  }
  event.preventDefault();
});

dialog.addEventListener('close', () => {
  if (dialog.open) return;
  if (location.hash === '#' + cards[current].dataset.slide) {
    if (history.state?.fromGrid) history.back();
    else history.replaceState(null, '', location.pathname + location.search);
  }
  photo.removeAttribute('src');
  cards[current].focus({preventScroll: true});
  cards[current].scrollIntoView({block: 'nearest'});
});

window.addEventListener('resize', () => {
  if (!dialog.open) return;
  dialog.classList.remove('zoomed');
  setZoom(false);
});

viewport.addEventListener('touchstart', event => {
  touchStart = event.touches.length === 1 ? event.touches[0] : null;
}, {passive: true});
viewport.addEventListener('touchend', event => {
  if (!touchStart || dialog.classList.contains('zoomed') || window.visualViewport?.scale > 1) return;
  const end = event.changedTouches[0];
  const dx = touchStart.clientX - end.clientX;
  const dy = touchStart.clientY - end.clientY;
  if (Math.abs(dx) > 50 && Math.abs(dx) > Math.abs(dy) * 1.5) go(current + Math.sign(dx));
  touchStart = null;
}, {passive: true});
