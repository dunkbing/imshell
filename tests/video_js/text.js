// named fonts, per-call font choice, ruby and --data; fonts come from --set font=<ttf>
video({
  width: 320, height: 180, fps: 30, frames: 4,
  fonts: { a: args.font, b: args.font },
  draw(f) {
    layer('back'); rect(0, 0, 320, 180, '#fff');
    const [w] = measure('hello', 20, { font: 'a' });
    text('hello', 10, 10, 20, '#000', { font: 'b' });
    data.words.forEach((x, i) => ruby(x.base, x.ruby, 10 + i * 120, 80, 30, '#000', { font: 'a', rubySize: 12 }));
    if (w <= 0) throw new Error('no width');
  },
});
