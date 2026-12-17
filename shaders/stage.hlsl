// The stage: backdrop, phone (flat or 3D), colour, filters, glow, heatmap, privacy shield, overlay.
Texture2D<float4> Phone : register(t0);      // already scaled to its size on the canvas
Texture2D<float4> Soft : register(t1);       // very soft copy
Texture2D<float> HeatTex : register(t2);     // touch heatmap
Texture2D<float4> Overlay : register(t3);    // texts, premultiplied
Texture2D<float4> Live : register(t4);       // live picture in the corner during a replay
SamplerState Lin : register(s0);
cbuffer Stage : register(b0) {
    float2 Canvas, PhonePx;
    float2 Center; float Time, Corner;
    float4 R0, R1, R2;                       // phone rotation, rows; R0.w = camera distance, R1.w = thickness, R2.w = 3D on
    float4 BackColor;
    float Vibrance, Contrast, Brightness, Glow;
    float Bass, Level, Hide, Heat;
    int Backdrop, Style, Filter, HasOverlay;
    float4 Pip;                              // x, y, w, h
    float Bezel, Beat; float2 Pad;
}

float Hash(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float Noise(float2 p) {
    float2 i = floor(p), f = p - i;
    f = f * f * (3 - 2 * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), f.x), lerp(Hash(i + float2(0, 1)), Hash(i + 1), f.x), f.y);
}
float Box(float2 p, float2 h, float r) { float2 q = abs(p) - h + r; return length(max(q, 0)) + min(max(q.x, q.y), 0) - r; }
float Lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float3 Tex(float2 uv) { return Phone.SampleLevel(Lin, uv, 0).rgb; }

// --- filters -------------------------------------------------------------------
float3 Crt(float2 uv) {
    float2 c = uv * 2 - 1;
    uv = (c * (1 + 0.035 * dot(c.yx, c.yx) * float2(1, 1))) * 0.5 + 0.5;
    if (any(uv < 0) || any(uv > 1)) return 0;
    float2 px = uv * PhonePx;
    float3 s = float3(Tex(uv + float2(0.9, 0) / PhonePx).r, Tex(uv).g, Tex(uv - float2(0.9, 0) / PhonePx).b);
    s += 0.35 * Soft.SampleLevel(Lin, uv, 0).rgb * s;
    float line_ = 0.72 + 0.28 * cos(px.y * 6.28318 / 4);
    float3 mask = lerp(1, float3(fmod(px.x, 3) < 1, fmod(px.x + 2, 3) < 1, fmod(px.x + 1, 3) < 1) * 1.6, 0.35);
    float2 v = uv * (1 - uv);
    return s * line_ * mask * 1.35 * saturate(pow(v.x * v.y * 28, 0.22));
}
float3 Handheld(float2 uv) {
    float cell = max(PhonePx.x, PhonePx.y) / 240;
    float2 px = floor(uv * PhonePx / cell);
    float l = Lum(Tex((px + 0.5) * cell / PhonePx));
    const float bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    int2 b = (int2)px & 3;
    l = floor(saturate(l * 1.05) * 3.4 + (bayer[b.y * 4 + b.x] / 16 - 0.45) * 0.9 + 0.5) / 3;
    const float3 pal[4] = {float3(15, 56, 15) / 255, float3(48, 98, 48) / 255, float3(139, 172, 15) / 255, float3(190, 210, 60) / 255};
    float3 c = pal[(int)clamp(round(l * 3), 0, 3)];
    float2 e = frac(uv * PhonePx / cell);
    return c * (min(e.x, e.y) * cell < 0.8 && cell > 3 ? 0.86 : 1);
}
float3 Vhs(float2 uv) {
    float row = floor(uv.y * 260), t = floor(Time * 24);
    float wob = (Hash(float2(row, t)) - 0.5) * 0.0025 + sin(uv.y * 9 + Time * 2.1) * 0.0012;
    float band = smoothstep(0.06, 0, abs(uv.y - frac(Time * 0.07) * 1.3 + 0.15));
    uv.x += wob + band * (Hash(float2(row, t + 3)) - 0.5) * 0.06;
    float y = Lum(Tex(uv));
    float3 far = Tex(uv + float2(0.006, 0)), near = Tex(uv - float2(0.005, 0));
    float3 c = y + float3(far.r - Lum(far), (Tex(uv).g - y) * 0.8, near.b - Lum(near)) * 1.15;
    c = lerp(c, float3(1, 0.96, 0.9) * c, 0.6) * 0.95 + 0.03;
    c += (Hash(uv * PhonePx + t) - 0.5) * 0.10 + band * Hash(float2(uv.x * 90 + t, row)) * 0.25;
    return c * (0.94 + 0.06 * sin(uv.y * 1600));
}
float3 Comic(float2 uv) {
    float2 d = 1.4 / PhonePx;
    float3 c = Tex(uv);
    float a = Lum(Tex(uv + d * float2(-1, -1))), b = Lum(Tex(uv + d * float2(1, -1))), e = Lum(Tex(uv + d * float2(-1, 1))), f = Lum(Tex(uv + d * float2(1, 1)));
    float edge = smoothstep(0.10, 0.30, length(float2(a + e - b - f, a + b - e - f)));
    float l = Lum(c);
    float3 flat_ = c / max(l, 0.04) * (floor(l * 5 + 0.5) / 5 + 0.03);
    float2 p = mul(float2x2(0.7071, -0.7071, 0.7071, 0.7071), uv * PhonePx) / 7;
    float dots = length(frac(p) - 0.5), size = sqrt(saturate(0.62 - l)) * 0.62;
    flat_ *= lerp(0.72, 1, smoothstep(size - 0.1, size + 0.1, dots));
    return lerp(saturate(lerp(Lum(flat_), flat_, 1.35)), 0.04, edge);
}
float3 Ascii(float2 uv) {
    float2 cell = float2(8, 12) * max(1, max(PhonePx.x, PhonePx.y) / 1800);
    float2 px = uv * PhonePx, id = floor(px / cell);
    float3 c = Phone.SampleLevel(Lin, (id + 0.5) * cell / PhonePx, 0).rgb * 0.5 + 0.25 * Tex((id + 0.25) * cell / PhonePx) + 0.25 * Tex((id + 0.75) * cell / PhonePx);
    float l = pow(saturate(Lum(c)), 0.8);
    // 5x5 glyphs: space . : + o * # @
    const int glyph[8] = {0, 4194304, 131200, 145536, 15255086, 22511061, 11512810, 15261486 + 4096};
    int n = glyph[(int)min(l * 8, 7)];
    int2 g = (int2)floor(frac(px / cell) * float2(6, 7)) - int2(0, 1);
    float on = all(g >= 0) && all(g < 5) ? (n >> (g.x + 5 * g.y)) & 1 : 0;
    return on * saturate(c / max(max(c.r, max(c.g, c.b)), 0.05)) * (0.45 + 0.75 * l) + c * 0.10;
}
float3 Thermal(float2 uv) {
    float l = saturate(Lum(Tex(uv)) * 1.05);
    const float3 p[6] = {float3(0, 0, 0.12), float3(0.28, 0, 0.55), float3(0.85, 0.08, 0.42), float3(1, 0.45, 0.05), float3(1, 0.86, 0.15), float3(1, 1, 0.92)};
    float x = l * 4.999;
    int i = (int)x;
    return lerp(p[i], p[i + 1], x - i);
}
float3 HeatColor(float h) { return saturate(float3(h * 2.2 - 0.5, h * 2.2 - 1.2 + 0.9 * saturate(1 - abs(h - 0.35) * 3), 1.1 - h * 2.2)); }

float3 Screen(float2 uv) {
    float3 c = Filter == 1 ? Crt(uv) : Filter == 2 ? Handheld(uv) : Filter == 3 ? Vhs(uv) : Filter == 4 ? Comic(uv) : Filter == 5 ? Ascii(uv) : Filter == 6 ? Thermal(uv) : Tex(uv);
    float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    c = lerp(Lum(c), c, 1 + Vibrance * (1 - sat * 0.7));           // weak colours gain more than strong ones
    c = (c - 0.5) * (1 + Contrast) + 0.5 + Brightness * 0.35;
    if (Heat > 0) {
        float h = saturate(HeatTex.SampleLevel(Lin, uv, 0));
        c = lerp(c, HeatColor(h), saturate(h * 2.2) * 0.72);
    }
    if (Hide > 0) {
        // Only the very soft copy may show through. Never mix in the sharp picture.
        float3 s = Soft.SampleLevel(Lin, uv + 0.02 * float2(sin(uv.y * 9 + Time), cos(uv.x * 7 + Time * 0.8)), 0).rgb;
        c = Hide >= 1 ? s * 0.45 + 0.02 : lerp(s * 0.45 + 0.02, c, (1 - Hide) * (1 - Hide));
    }
    return saturate(c);
}

// --- backdrops -----------------------------------------------------------------
float3 Aurora(float2 uv) {
    float t = Time * 0.12;
    float2 q = uv * float2(Canvas.x / Canvas.y, 1) * 1.6;
    float a = Noise(q + float2(t, -t * 0.7)), b = Noise(q * 1.7 + float2(-t * 0.8, t) + a * 1.5), c = Noise(q * 0.8 + b + t * 0.5);
    float3 c0 = Soft.SampleLevel(Lin, float2(0.2, 0.25), 0).rgb, c1 = Soft.SampleLevel(Lin, float2(0.8, 0.3), 0).rgb, c2 = Soft.SampleLevel(Lin, float2(0.5, 0.8), 0).rgb;
    float3 m = lerp(lerp(c0, c1, smoothstep(0.2, 0.8, a)), c2, smoothstep(0.25, 0.8, b));
    m = lerp(Lum(m), m, 1.9);
    m = m * (0.55 + 0.55 * c) + 0.025 * float3(0.5, 0.6, 1);
    return saturate(m * (0.85 + 0.35 * Bass * saturate(Glow * 2)));
}
float3 Synthwave(float2 uv) {
    float2 p = (uv - float2(0.5, 0.56)) * float2(Canvas.x / Canvas.y, 1);
    float3 sky = lerp(float3(0.16, 0.02, 0.28), float3(0.02, 0.01, 0.09), saturate(-p.y * 1.9));
    sky += step(0.9975, Hash(floor(uv * Canvas / 3))) * 0.6 * saturate(-p.y * 3);
    float r = length(p - float2(0, -0.10)), sun = smoothstep(0.342, 0.338, r);
    float cut = p.y > -0.16 ? step(0.35 + (p.y + 0.16) * 2.2, frac(p.y * 24)) : 1;     // the bands widen towards the horizon
    sky = lerp(sky, lerp(float3(1, 0.85, 0.25), float3(1, 0.12, 0.55), saturate((p.y + 0.44) * 2.0)), sun * cut);
    sky += float3(0.9, 0.15, 0.5) * 0.22 * exp(-max(r - 0.34, 0) * 7);
    if (p.y < 0) return sky;
    float z = 0.22 / (p.y + 0.012);
    float2 grid = float2(p.x * z * 2.2, z * 1.6 + Beat);
    float2 w = fwidth(grid) * 1.3, e = abs(frac(grid - 0.5) - 0.5);
    float l = max(smoothstep(w.x * 1.6, 0, e.x), smoothstep(w.y * 1.6, 0, e.y));
    float3 ground = lerp(float3(0.03, 0.0, 0.09), float3(0.95, 0.15, 0.85), l * saturate(1.7 - z * 0.13));
    return ground + float3(0.8, 0.1, 0.5) * 0.4 * exp(-p.y * 18) + float3(0.1, 0.5, 0.9) * l * 0.35 * Bass;
}

float4 main(float4 pos : SV_Position) : SV_Target {
    float2 p = pos.xy, uv = p / Canvas;
    float4 c = float4(0, 0, 0, 1);
    if (Backdrop == 1) {
        // The phone's own picture, very soft and large, centred on the phone wherever it stands.
        // Mirrored beyond its edges, so a phone at the top or bottom has no smeared rows below or above it.
        float ca = Canvas.x / Canvas.y, pa = PhonePx.x / PhonePx.y;
        float2 q = (p - Center) / Canvas * (ca > pa ? float2(1, pa / ca) : float2(ca / pa, 1)) * 0.85 + 0.5;
        q = 1 - abs(1 - fmod(abs(q), 2));
        float3 s = Soft.SampleLevel(Lin, q, 0).rgb;
        c.rgb = saturate(lerp(Lum(s), s, 1.35) * 0.55);
        c.rgb += (Hash(p) - 0.5) / 255;
    } else if (Backdrop == 2) c.rgb = Aurora(uv) + (Hash(p) - 0.5) / 255;
    else if (Backdrop == 3) c = 0;
    else if (Backdrop == 4) c = BackColor;
    else if (Backdrop == 5) c.rgb = saturate(Synthwave(uv));

    bool deep = R2.w > 0;
    float2 half_ = PhonePx / 2, body = half_ + Bezel;
    float corner = Corner + Bezel;
    float2 hit = p - Center;
    float3 o = 0, d = 0;
    if (deep) {
        float3 ow = float3(0, 0, -R0.w), dw = float3(p - Center, R0.w);
        o = R0.xyz * ow.x + R1.xyz * ow.y + R2.xyz * ow.z;
        d = R0.xyz * dw.x + R1.xyz * dw.y + R2.xyz * dw.z;
        hit = (o + d * (-o.z / d.z)).xy;
    }
    float sd = Box(hit, body, corner);

    if (Style > 0 && Backdrop != 4) {                             // soft shadow
        float sh = Box(p - Center - float2(0, Canvas.y * 0.012), body * 0.985, corner);
        float s = 0.55 * exp(-max(sh, 0) / (Canvas.y * 0.022)) * saturate(1 + sh / 4 + 1);
        if (Backdrop == 3) c.a = max(c.a, sd > 0 ? s : 0); else c.rgb *= 1 - s;
    }
    if (Glow > 0) {                                               // light spilling from the screen, pulsing with the sound
        float2 e = clamp(hit / PhonePx + 0.5, 0.02, 0.98);
        float3 col = Soft.SampleLevel(Lin, e, 0).rgb;
        col = lerp(Lum(col), col, 1.8) + 0.04;
        float reach = Canvas.y * (0.03 + 0.10 * Bass);
        float a = Glow * (0.45 + 1.3 * Bass) * exp(-max(sd, 0) / reach);
        c.rgb += col * a;
        if (Backdrop == 3) c.a = max(c.a, saturate(a * Lum(col) * 2));
    }

    float3 body_ = 0;
    float cover = saturate(0.5 - sd);
    if (deep && cover < 1) {                                      // the visible side of the case
        float2 back = (o + d * ((R1.w - o.z) / d.z)).xy;
        if (min(sd, Box(back, body, corner)) < 1.5) {             // a ray that passes the case at all
            // March to the first depth inside the case, then pin the edge down by halving the step.
            const int N = 24;
            float z0 = 0, z1 = R1.w, best = 1e9;
            bool found = false;
            for (int k = 1; k <= N && !found; k++) {
                float z = R1.w * k / N, e = Box((o + d * ((z - o.z) / d.z)).xy, body, corner);
                best = min(best, e);
                if (e < 0) { z1 = z; found = true; } else z0 = z;
            }
            if (found)
                for (int j = 0; j < 6; j++) {
                    float zm = (z0 + z1) / 2;
                    if (Box((o + d * ((zm - o.z) / d.z)).xy, body, corner) < 0) z1 = zm; else z0 = zm;
                }
            float s = saturate(0.5 - best);                        // smooth outline
            if (s > 0) {
                float z = found ? z1 : R1.w * 0.5, t = z / R1.w;
                float2 h = (o + d * ((z - o.z) / d.z)).xy;
                float2 n = normalize(max(abs(h) - body + corner, 0.001) * sign(h));
                float shade = 0.32 + 0.30 * dot(n, normalize(float2(-0.6, -0.8))) + 0.35 * exp(-pow((t - 0.3) / 0.12, 2));
                c = lerp(c, float4(saturate(float3(0.62, 0.65, 0.72) * shade), 1), s);
            }
        }
    }
    if (cover > 0) {
        float scr = Box(hit, half_, Corner);
        float2 suv = hit / PhonePx + 0.5;
        float3 s = Screen(clamp(suv, 0.0005, 0.9995));
        if (Style >= 2) {
            float rim = smoothstep(2.5, 0, abs(sd + 1.5));
            body_ = lerp(float3(0.015, 0.016, 0.02), float3(0.45, 0.48, 0.55), rim * 0.7);
            s = lerp(body_, s, saturate(0.5 - scr));
        }
        if (deep) {                                               // glass reflection that moves with the tilt
            float g = dot(suv - 0.5, float2(0.8, 0.6)) + R2.x * 1.6 + R2.y * 1.2;
            s += 0.07 * smoothstep(0.22, 0.0, abs(g - 0.12)) + 0.04 * smoothstep(0.06, 0.0, abs(g + 0.22));
        }
        c = lerp(c, float4(s, 1), cover);
    }

    if (Pip.z > 0) {
        float2 q = p - Pip.xy - Pip.zw / 2;
        float r = min(Pip.z, Pip.w) * 0.05, s = Box(q, Pip.zw / 2 + 3, r + 3);
        if (s < 1) {
            float3 l = Hide > 0 ? Soft.SampleLevel(Lin, (p - Pip.xy) / Pip.zw, 0).rgb * 0.4 : Live.SampleLevel(Lin, (p - Pip.xy) / Pip.zw, 0).rgb;
            l = lerp(float3(1, 0.25, 0.3), l, saturate(0.5 - Box(q, Pip.zw / 2, r)));
            c = lerp(c, float4(l, 1), saturate(0.5 - s));
        }
    }
    if (HasOverlay) {
        float4 t = Overlay.Load(int3(p, 0));
        c = float4(t.rgb + c.rgb * (1 - t.a), t.a + c.a * (1 - t.a));
    }
    return c;
}
