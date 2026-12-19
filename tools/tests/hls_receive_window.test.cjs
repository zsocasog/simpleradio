const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const root = path.resolve(__dirname, '../..');
const read = p => fs.readFileSync(path.join(root, p), 'utf8');
const source = read('src/audio/hls_receive_window.cpp');

function simulate() {
  const receive = source.slice(source.indexOf('{', source.indexOf('void __wrap_tcp_recved(')))
    .replace('static uint32_t granted = 0;', '')
    .replaceAll('const uint32_t ', 'const ')
    .replaceAll('pcb->', 'pcb.').replace('uint32_t(pcb.rcv_wnd)', 'pcb.rcv_wnd');
  const mailbox = source.slice(source.indexOf('{', source.indexOf('err_t __wrap_sys_mbox_new(')),
    source.indexOf('extern "C" void __real_tcp_recved(')).replace('const TaskHandle_t ', 'const ');
  const ctx = vm.createContext({
    granted: 0, selected: 0, owner: null, currentTask: 1, native: 0, acks: 0, sent: 0,
    TCP_WND: 5760, TCP_WND_UPDATE_THRESHOLD: 1440, ESTABLISHED: 4, DEFAULT_TCP_RECVMBOX_SIZE: 6,
    queueSize: 36, targetWindow: 32 * 1436, audioPorts: {load: () => ctx.selected},
    hlsOwner: {load: () => ctx.owner}, xTaskGetCurrentTaskHandle: () => ctx.currentTask,
    ports: (local, remote) => (local << 16 | remote) >>> 0,
    __real_sys_mbox_new: (_, size) => size, __real_tcp_recved: () => ctx.native++,
    tcp_update_rcv_ann_wnd: pcb => pcb.rcv_wnd - pcb.announced,
    tcp_ack_now: () => ctx.acks++, tcp_output: pcb => { pcb.announced = pcb.rcv_wnd; ++ctx.sent; }
  });
  vm.runInContext('function receive(pcb, len) ' + receive + '\nfunction mailbox(box, size) ' + mailbox, ctx);
  return ctx;
}

test('ordinary clients and unrelated sockets keep the native receive path', () => {
  const c = simulate();
  const audio = {local_port: 51000, remote_port: 443, state: 4, rcv_wnd: 2000, announced: 2000};
  c.receive(audio, 100);
  c.selected = c.ports(51000, 443);
  c.receive({...audio, local_port: 51001}, 100);
  c.receive({...audio, remote_port: 80}, 100);
  c.receive({...audio, state: 5}, 100);
  assert.equal(c.native, 4);
  assert.equal(c.acks, 0);
  assert.equal(c.mailbox({}, 6), 6);
  c.owner = 1;
  assert.equal(c.mailbox({}, 6), 36);
  assert.equal(c.mailbox({}, 4), 4);
  c.currentTask = 2;
  assert.equal(c.mailbox({}, 6), 6);
});

test('FLAC window grants headroom once per connection, then credits only consumed bytes', () => {
  const c = simulate();
  const p = {local_port: 51000, remote_port: 443, state: 4, rcv_wnd: 0, announced: 0};
  c.selected = c.ports(51000, 443);
  c.receive(p, 200);
  assert.equal(p.rcv_wnd, c.targetWindow - c.TCP_WND + 200);
  c.receive(p, 100);
  assert.equal(p.rcv_wnd, c.targetWindow - c.TCP_WND + 300);
  assert.equal(c.sent, 1);
  c.receive(p, 65535);
  assert.equal(p.rcv_wnd, c.targetWindow);
  assert.equal(c.acks, 2);
  c.selected = 0;
  c.receive(p, 10);
  assert.equal(c.native, 1);
  assert.match(read('tools/patch_audio_network.py'), /SimpleRadioAudio::selectFlacSocket\(0, 0\)/);
  assert.match(read('src/audio/hls_flac_pump.inc'), /selectFlacSocket\(m_client->localPort\(\), m_client->remotePort\(\)\)/);
});
