'use strict';
const $ = id => document.getElementById(id);
const all = selector => document.querySelectorAll(selector);
const native = typeof window.ksu?.exec === 'function';
let sequence = 0, busy = false, timer, loaded = false, log = 'status';
const fields = ['cpus','ram','pins','dns','disk'];
const quote = value => "'" + String(value).replaceAll("'", "'\\''") + "'";

function exec(...args) {
  if (!native) return Promise.resolve('');
  return new Promise((resolve, reject) => {
    const callback = 'hostedReply' + (++sequence);
    window[callback] = (code, out, err) => {
      delete window[callback];
      if (Number(code)) reject(new Error(err || out || '执行失败'));
      else resolve(out || '');
    };
    const cmd = 'sh /data/adb/modules/hosted_linux/ctl.sh ' + args.map(quote).join(' ');
    try { window.ksu.exec(cmd, '{}', callback); }
    catch (e) { delete window[callback]; reject(e); }
  });
}
function notify(message) {
  const box = document.querySelector('aside');
  box.textContent = message;
  box.hidden = false;
  clearTimeout(timer);
  timer = setTimeout(() => box.hidden = true, 5500);
}
function confirmAction(message) {
  const dialog = document.querySelector('dialog');
  dialog.querySelector('p').textContent = message;
  dialog.returnValue = 'cancel';
  return new Promise(resolve => {
    dialog.onclose = () => resolve(dialog.returnValue === 'ok');
    dialog.showModal();
  });
}
async function refresh() {
  const status = await exec('status');
  const own = status.includes('KO 已加载');
  const other = status.includes('KO 由其他');
  const running = /\bstate=(running|queued|uploading|stopping)\b/.test(status);
  const disk = /^config .+ ext4$/m.test(status) ? 'ext4' : 'squashfs';
  const image = status.split('\n').some(line => line.trim().endsWith('../rootfs.' + disk));
  const auto = status.includes('开机加载 已开启');
  $('kmi').textContent = 'ARM64 · ' + (status.match(/^KMI (.+)/m)?.[1] || 'EL1');
  $('state').textContent = running ? '客体运行中' : own ? '内核模块已加载' : other ? '其他实例已加载' : '内核模块未加载';
  $('guide').textContent = other ? '请先关闭原实例并卸载模块。' : !own ? '手动加载后即可配置开机行为。' :
    running ? '打开串口查看启动进度或登录。' : !image ? '前往磁盘页导入 rootfs.' + disk + '。' : '确认硬件设置后即可启动。';
  $('load').hidden = own || other;
  $('start').hidden = !own || running;
  $('start').disabled = !image;
  $('unload').hidden = !own || running;
  $('auto').textContent = auto ? '已开启 · 点击关闭' : '已关闭 · 点击开启';
  $('auto').classList.toggle('on', auto);
  $('auto').disabled = !auto && !(own && status.includes('手动验证 已通过'));
  $('auto').dataset.action = auto ? 'disable' : 'enable';
  $('files').textContent = status.split('\n').filter(x => x.includes('../rootfs.')).join('\n') || '尚未导入镜像';
  const config = status.match(/^config (.+)$/m)?.[1].split(' ');
  if (config && !loaded) fields.forEach((id,i) => $(id).value = config[i] === '-' ? '' : config[i]);
  loaded = true;
  if (!$('logs').hidden) $('output').textContent = log === 'status' ? status : await exec(log);
  if (!$('serial').hidden) {
    const el = $('console');
    el.textContent = (await exec('console')).replace(/\x1b\[[0-9;?]*[A-Za-z]/g, '');
    el.scrollTop = el.scrollHeight;
  }
}
async function perform(action, ...args) {
  if (busy || !native) return;
  busy = true;
  try {
    if (action) {
      notify('正在执行，请稍候…');
      const out = await exec(action, ...args);
      notify(out.trim().slice(-280) || '操作完成');
    }
    await refresh();
  } catch (e) { notify(e.message); }
  finally { busy = false; }
}
const warnings = {
  load:'确认在本机加载 Hosted 内核模块？只应在测试设备上使用。',
  enable:'以后每次开机加载当前 KO？客体仍需手动启动。',
  start:'确认启动可信客体？客体故障可能导致宿主重启。',
  grow:'已正常关机且镜像未挂载？扩容将替换现有备份。',
  backup:'已正常关机且镜像未挂载？将替换已有备份。',
  restore:'已关机且镜像未挂载？恢复会丢弃备份后的所有修改。',
  delete:'确认永久删除唯一备份？'
};
document.addEventListener('click', async event => {
  const {tab,action,log:source,import:format} = event.target.dataset;
  if (tab) {
    all('section').forEach(s => s.hidden = s.id !== tab);
    all('nav button').forEach(b => b.classList.toggle('active',b.dataset.tab === tab));
    perform();
  } else if (source) { log = source; perform(); }
  else if (action && native && !busy) {
    if (warnings[action] && !await confirmAction(warnings[action])) return;
    perform(action, ...(action === 'grow' ? [$('size').value] : []));
  } else if (format && native && await confirmAction('确认信任并复制 Download/rootfs.'+format+'？')) {
    perform('import',format);
  }
});
$('refresh').onclick = () => perform();
$('save').onclick = () => perform('config',...fields.map(id => $(id).value.trim()));
$('line').form.onsubmit = event => {
  event.preventDefault();
  if (!busy && native) { perform('send',$('line').value); $('line').value = ''; }
};
$('preview').hidden = native;
if (!native) all('button:not([data-tab]),input,select').forEach(el => el.disabled = true);
document.querySelector('nav button').classList.add('active');
$('start').hidden = $('unload').hidden = true;
if (native) {
  perform();
  setInterval(() => { if (!document.hidden && !$('serial').hidden) perform(); }, 2500);
}
