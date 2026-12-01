// the multiply post effect: a texture over the frame, in each fit; --set paper=<png>
video({ width: 200, height: 120, fps: 30, frames: 6,
  draw(f) { layer('back'); rect(0, 0, 200, 120, '#fff'); path('M20,20 C80,0 120,120 180,90', { color: '#111', width: 8, widths: [2, 9, 3], trim: [0, f.index / 5] }); },
  post: [{ effect: 'multiply', image: args.paper, opacity: 0.8, fit: 'tile' }, { effect: 'multiply', image: args.paper, opacity: 0.3, fit: 'stretch' }, { effect: 'multiply', image: args.paper, opacity: 0.3 }] });
