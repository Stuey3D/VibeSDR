// vibedsp/gpu_front_vk/common.glsl — shared by the Vulkan compute kernels (gpu_front_vk.cpp). The ARITHMETIC IS THE
// METAL KERNELS' (gpu_front.mm), line for line: the CPU comparison that proved those proves these.
// ★ int16 samples are read as 32-bit words: no 16-bit storage feature needed (every GPU has 32-bit storage buffers).
int s16at(uint w, uint hi) { return bitfieldExtract(int(w), int(hi) * 16, 16); }
vec2 cmul(vec2 a, vec2 b) { return vec2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
