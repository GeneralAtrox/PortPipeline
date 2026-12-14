// Replay an N64 pad route in ares-64's headless runner and save VI frames.
// Args: rom, output prefix, pads [[firstVI, endVI, mask], ...], shots [VI, ...].
// The emulated VI count is the capture clock. Angrylion renders every field.
// Mask bits follow the port's --pad: Start 0x10000000, A 0x80000000,
// C-Up 0x80000, D-Down 0x4000000, stick X in bits 8-15 and Y in bits 0-7.
const [rom, prefix, inputs, targets] = ares.args;
const pads = JSON.parse(inputs);
const shots = JSON.parse(targets);
ares.setRenderer('angrylion');
ares.loadRom(rom);
ares.resume();
const pad = ares.controller(1);
// Map the port's signed byte to ares' unit circle, including its dead zone.
const radius = (76 + Math.sqrt(76*76 - 2*Math.sqrt(2)*69*7))/Math.sqrt(2);
function axis(x) {
  x = (x<<24)>>24;
  return x ? Math.sign(x)*(7+(Math.abs(x)+0.25)*(radius-7)/radius)/radius : 0;
}
const schedule = new Set(shots);
for (const [a, b] of pads) { schedule.add(a); schedule.add(b); }
for (const vi of [...schedule].sort((a, b) => a-b)) {
  if (vi > shots[shots.length-1]) break;
  ares.waitFrames(vi-ares.frameCount());
  if (shots.includes(vi)) {
    const frame = ares.screenshot();
    if (ares.frameCount() !== vi) throw Error('VI changed during screenshot');
    frame.save(prefix+'-'+vi+'.png');
    console.log(vi, frame.width, frame.height, frame.sha256);
  }
  pad.clear();
  let bits = 0;
  for (const [a, b, m] of pads) if (a <= vi && vi < b) bits = m;
  if (bits & 0x10000000) pad.hold('Start');
  if (bits & 0x80000000) pad.hold('A');
  if (bits & 0x80000) pad.hold('C-Up');
  if (bits & 0x4000000) pad.hold('Down');
  pad.stick(axis(bits>>8), -axis(bits));
}
ares.closeRom();
