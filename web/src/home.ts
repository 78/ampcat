function el<T extends HTMLElement = HTMLElement>(selector: string): T {
  const node = document.querySelector<T>(selector);
  if (!node) throw new Error(`Missing homepage element: ${selector}`);
  return node;
}

const menu = el('.menu');
function toggleMenu(open: boolean) {
  menu.setAttribute('aria-expanded', String(open));
}
menu.onclick = () => toggleMenu(menu.getAttribute('aria-expanded') !== 'true');
document.addEventListener('click', (event) => {
  if (event.target !== menu) toggleMenu(false);
});
document.addEventListener('keydown', (event) => {
  if (event.key === 'Escape' && menu.getAttribute('aria-expanded') === 'true') {
    toggleMenu(false);
    menu.focus();
  }
});

const tail = el<HTMLDetailsElement>('#tail');
el('#tail-link').onclick = () => {
  tail.open = true;
};
function revealTail() {
  if (location.hash === '#tail') tail.open = true;
}
revealTail();
window.addEventListener('hashchange', revealTail);

const views = [
  {
    label: '拆解',
    image: 'assembly',
    title: '从上盖到主板',
    notes:
      '导光件把板载指示灯的光引到猫爪旁。上下软垫为主板定位。图中主板为结构示意，器件布局请看 PCB 正反面。',
  },
  {
    label: '尺寸',
    image: 'dimensions',
    title: '插在电脑上有多大？',
    notes: '铝壳长 40.6 mm、宽 14.5 mm、厚 5.8 mm。公头露出 6.7 mm，另一端的母座连接被测设备。',
  },
  {
    label: '剖面',
    image: 'section',
    title: '合壳前先看间隙',
    notes: '导光件需要对齐指示灯，底壳还要为背面的元件和烧录触点留出空间。图示为设计尺寸，配合有待实物验证。',
  },
  {
    label: 'PCB 正面',
    image: 'pcb-front',
    title: '沿着电流走一遍',
    notes: '左端公头接电脑，右端母座接被测设备。板边成排的采样电阻和放大器把不同大小的电流转换成电压信号。',
  },
  {
    label: 'PCB 背面',
    image: 'pcb-back',
    title: '翻过来看主控',
    notes: '背面布置了主控和烧录触点。四层板采用双面贴片，含公头舌片的板长为 36.875 mm，宽 13 mm。',
  },
];

function select(group: HTMLElement, current: HTMLButtonElement) {
  group.querySelectorAll('button').forEach((b) => b.setAttribute('aria-pressed', String(b === current)));
}

const gallery = el('#gallery');
const pic = el<HTMLImageElement>('#pic');
for (const view of views) {
  const button = document.createElement('button');
  button.textContent = view.label;
  gallery.append(button);
  button.onclick = () => {
    select(gallery, button);
    pic.src = `/images/${view.image}.webp`;
    pic.alt = `AmpCat ${view.label} · ${view.title}`;
    el('#rev').textContent = view.image.startsWith('pcb-') ? '主板 v1.0 · 已实板验证' : '外壳设计 · 待试装';
    el('#caption').textContent = view.title;
    el('#notes').textContent = view.notes;
  };
}
el('#gallery button').click();

const zoom = el<HTMLDialogElement>('#zoom');
const detail = el<HTMLImageElement>('#zoom img');
function enlarge() {
  zoom.classList.remove('big');
  detail.src = pic.src;
  detail.alt = pic.alt;
  zoom.showModal();
  zoom.scrollTo(0, 0);
}
el('#full').onclick = enlarge;
el('#enlarge').onclick = enlarge;
el('#zoom button').onclick = () => zoom.close();
zoom.onclick = (e) => {
  if (e.target === zoom) zoom.close();
};
detail.onclick = () => {
  zoom.style.setProperty('--full-width', detail.naturalWidth + 'px');
  zoom.classList.toggle('big');
};

const explanation = [
  '电脑给 AmpCat 供电。主控可以单独关断开发板的电源，方便反复观察它重新上电时的电流变化。',
  '休眠时用灵敏的小电流档，唤醒后自动换挡。主控把采样结果传给浏览器，Monitor 按时间绘制电流波形。',
  '图中是 USB 透传模式。切到 UART 时，开关把开发板的数据线接到主控串口。切到高阻模式则断开这条数据通路。',
];
const paths = el('#paths');
paths.querySelectorAll('button').forEach((button, i) => {
  button.onclick = () => {
    select(paths, button);
    document.querySelectorAll('.flow .row').forEach((row, j) => row.classList.toggle('active', i === j));
    el('#explain').textContent = explanation[i];
  };
});
el('#paths button:nth-child(2)').click();
