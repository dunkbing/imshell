// svg paths: every command, trim, taper, jitter and pathAt, deterministic (verify)
const D = [
  'M31.5,21.5c1.38,1.38,1.95,2.62,1.95,5.12c0,10.12-0.45,28.75-0.45,41.1',
  'M33,23.5C49,22.5,63,21.5,76.5,20.5c4.5-.5,6.5,1.5,6.5,4.5v57.5',
  'M32,48h50M30,75 H82',
  'M10 60 Q 30 20 50 60 T 90 60',
  'M10 90 s20 -30 40 0 S 70 120 90 90 z',
];
video({
  width: 640, height: 360, fps: 30, frames: 40,
  draw(f) {
    layer('back'); rect(0, 0, 640, 360, '#f4efe4');
    const t = interpolate(f.position, [0, 30], [0, 1], 'inOut');
    D.forEach((d, i) => {
      const o = { x: 20 + i * 120, y: 40, scale: 1.1, color: '#222', width: 5, trim: [0, t], widths: [2, 7, 3], jitter: i % 2 ? 0.5 : 0, seed: i };
      path(d, o);
      const p = pathAt(d, t, o);
      circle(p.x, p.y, 3, '#c00');
    });
    const len = pathLength(D[0], { scale: 2 });
    path(D[1], { x: 40, y: 200, scale: 2.2, color: rgba(20, 20, 20, 1), width: 9, trim: [0.2, 0.2 + 0.6 * t] });
    text('len ' + Math.round(len), 300, 300, 20, '#222');
  },
});
