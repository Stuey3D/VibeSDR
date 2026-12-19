// four-step FFT N = N1·N2, radix-2 in shared memory, precise twiddle table W_N^j (gpu_front.mm's f4a/f4b)
layout(local_size_x_id = 0) in;   // = R/2 (specialization constant)
layout(std430, set = 0, binding = 0) readonly buffer In { vec2 v[]; } src;
layout(std430, set = 0, binding = 1) writeonly buffer Out { vec2 v[]; } dst;
layout(std430, set = 0, binding = 2) readonly buffer Tw { vec2 v[]; } tw;
layout(push_constant) uniform P { uint N; uint N1; uint N2; uint log1; uint log2; uint hop; uint B; } p;
shared vec2 s[1024];
uint brev(uint x, uint bits) { return bitfieldReverse(x) >> (32u - bits); }
void tgfft(uint R, uint t) {
  for (uint len = 2u; len <= R; len <<= 1) {
    const uint h = len >> 1; const uint grp = t / h, pos = t % h; const uint i = grp * len + pos, j = i + h;
    const vec2 w = tw.v[pos * (p.N / len)];
    const vec2 u = s[i], v = cmul(s[j], w); s[i] = u + v; s[j] = u - v;
    barrier();
  }
}
