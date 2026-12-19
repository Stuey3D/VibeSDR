// four-step FFT N = N1·N2, radix-2 in shared memory, precise twiddle table W_N^j (gpu_front.mm's f4a/f4b, same arithmetic)
// ★★ 12-19 C COLUMNS (rows) A WORKGROUP: the plain kernel read lin and wrote spec at a stride of N2/N1 elements — every
//    thread its own cache line. With C neighbours side by side the loads/stores walk C consecutive addresses (a 64-byte line
//    at C = 8). The butterflies are unchanged: each column's own radix-2, one butterfly a thread a stage.
layout(local_size_x_id = 0) in;               // = C · R/2 (specialization constant)
layout(constant_id = 1) const uint C = 1u;    // columns (f4a) / rows (f4b) a workgroup
layout(std430, set = 0, binding = 0) readonly buffer In { vec2 v[]; } src;
layout(std430, set = 0, binding = 1) writeonly buffer Out { vec2 v[]; } dst;
layout(std430, set = 0, binding = 2) readonly buffer Tw { vec2 v[]; } tw;
layout(push_constant) uniform P { uint N; uint N1; uint N2; uint log1; uint log2; uint hop; uint B; } p;
shared vec2 s[1024];                          // C · R ≤ 1024 (the host picks C so)
shared vec2 sw[512];                          // ★ this pass's R/2 twiddles W_R^i = W_N^(i·N/R), read once from the table
uint brev(uint x, uint bits) { return bitfieldReverse(x) >> (32u - bits); }
// call after the loads' barrier: the twiddles are loaded here, then one more barrier
void tgfft(uint R, uint t) {
  const uint half_ = R >> 1, c = t / half_, u = t % half_, base = c * R;
  for (uint q = t; q < half_; q += gl_WorkGroupSize.x) sw[q] = tw.v[q * (p.N / R)];
  barrier();
  for (uint len = 2u; len <= R; len <<= 1) {
    const uint h = len >> 1; const uint grp = u / h, pos = u % h; const uint i = base + grp * len + pos, j = i + h;
    const vec2 w = sw[pos * (R / len)];   // = W_N^(pos·N/len), the same table entry as before
    const vec2 a = s[i], v = cmul(s[j], w); s[i] = a + v; s[j] = a - v;
    barrier();
  }
}
