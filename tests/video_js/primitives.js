// meshRect, glow and triangle: a frame of them must be the same played or sought
video({
  width: 320, height: 180, fps: 30, frames: 30,
  draw(f) {
    layer('back');
    meshRect(0, 0, 320, 180, '#102040', '#8030c0', '#ff4080', '#20c060');
    glow(160, 90, 80 + f.index, rgba(255, 255, 255, 0.5));
    layer('front');
    triangle(40, 40, 40, 120, 100, 90, '#ffffff');
    triangle(260, 40, 200, 90, 260, 120, '#ffffff');
  },
});
