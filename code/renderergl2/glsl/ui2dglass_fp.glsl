uniform sampler2D u_DiffuseMap;		// the filters' result before the glass: the frost
uniform sampler2D u_GlassStateMap;	// the glass pass: this frame's state; the state pass: the frame before's
uniform sampler2D u_GlassScreenMap;	// the state pass: the screen drawn at MEAN_SIZE, for its mean

// A glass filter's two passes (tr_ui2d_layers.c): u_GlassPass 0 the glass,
// the composite's last pass, into its destination; 1 its state, the column
// of three texels of a glass in the state texture, just before. The face
// reads its own place; a convex superellipse bevel at the rim refracts rays
// inward by Snell's law with optional RGB dispersion, clamped inside the
// pane, lit by a thin directional specular rim and continuous Fresnel edge
uniform int    u_GlassPass;
uniform vec4   u_Color;			// the composite's opacity
uniform float  u_ColorScale;		// tr.frameLight: the 2D draws display white at this

// the shape, in the 2D target's pixels, rows up: x, y, width and height,
// and its corners' radii by quadrant, bottom left, bottom right, top right
// and top left
uniform vec4   u_GlassBox;
uniform vec4   u_GlassRadii;
// the bevel's width in pixels, highlight strength, and optional dark hairline
uniform vec3   u_GlassRim;
// convex Snell bevel optics: bevelPower (p), effective IOR, elevation (px), bevelHeight (px)
uniform vec4   u_GlassOptics;
// specular & dispersion: perimeter Fresnel floor, rimStroke (px), effective dispersion, optical lift
uniform vec4   u_GlassSpec;
// a pixel taken back to where it lies on the shape, about its center, rows
// up: a row-major 2x2 matrix, the identity but while it wobbles
uniform vec4   u_GlassDeform;
uniform vec2   u_GlassLight;		// toward the light, a unit vector, rows up
uniform vec3   u_GlassDarkColor;
uniform vec3   u_GlassLightColor;
uniform vec4   u_GlassTint;		// the tint's least and most, its dark goal and its light goal
uniform int    u_GlassMode;		// 0 dark, 1 light, 2 either, by the state
// a press's glow: where, rows up, the pixels it fades over, its strength
uniform vec4   u_GlassGlow;
// live hover cursor (x, y rows up, reach radius, strength) and click-origin
// refractive ripple (x, y rows up, ring radius, strength)
uniform vec4   u_GlassHover;
uniform vec4   u_GlassRipple;
uniform vec2   u_InvTargetRes;		// 1 / the 2D target's size
uniform vec2   u_GlassStateCoord;	// the glass's first state texel's center; the others are rows above it
// the state pass's steps this frame: the slow brightness's weight, the
// tint's brightness's weight easing back and following a gentle
// brightening, and how far the look turns toward the one chosen
uniform vec4   u_GlassSmoothing;
uniform int    u_GlassStart;		// 1 when the glass wasn't drawn the frame before

varying vec2   var_TexCoord;		// the glass pass's quad covers the target: p / its size

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
// a state texel's height: the state is three rows high
const float STATE_ROW = 1.0 / 3.0;
// the screen's mean's texels (tr_ui2d_layers.c's SCREEN_MEAN_WIDTH and
// SCREEN_MEAN_HEIGHT)
const vec2 MEAN_SIZE = vec2(32.0, 32.0);
// a flash, which the tint meets at once: the backdrop this much brighter
// than the frame before (darker, under a light tint), and the screen's
// brightness this much too, as an explosion or a muzzle flash lights it;
// a turn moves the picture under a glass but hardly changes the screen's
const float FLASH = 0.2, FLASH_SCREEN = 0.06;
// the slow brightness's thresholds: up to light past one, down to dark
// again below the other
const float LIGHT_ABOVE = 0.62, DARK_BELOW = 0.45;

// a texel's color in display units, as if opaque, which the backdrop is
vec3 Straight(vec4 texel)
{
	return texel.a > 0.0 ? texel.rgb / (texel.a * u_ColorScale) : vec3(0.0);
}

float CornerRadius(vec2 p, float minHalf)
{
	return min(p.x < 0.0 ? (p.y < 0.0 ? u_GlassRadii.x : u_GlassRadii.w) : (p.y < 0.0 ? u_GlassRadii.y : u_GlassRadii.z),
		minHalf);
}

// q's signed distance from a box around 0 with corners of radius r, and the
// box's outward normal there
float BoxDistance(vec2 q, vec2 halfSize, float r, out vec2 n)
{
	vec2 e = abs(q) - halfSize + r;
	vec2 s = vec2(q.x < 0.0 ? -1.0 : 1.0, q.y < 0.0 ? -1.0 : 1.0);

	if (e.x > 0.0 && e.y > 0.0)
		n = normalize(e) * s;
	else
		n = e.x > e.y ? vec2(s.x, 0.0) : vec2(0.0, s.y);
	return length(max(e, 0.0)) + min(max(e.x, e.y), 0.0) - r;
}

// Inward Snell displacement (in pixels along -nb) for a convex superellipse
// bevel h(u) = (1 - (1 - u)^p)^(1/p), where u = t / rim goes from 0 at the
// edge to 1 at the flat face. Bounded cleanly at t -> 0 and clamped within
// the pane's opposite wall (maxDisp)
float SnellDisp(float t, float rim, float p, float ior, float zBase, float hBevel, float maxDisp)
{
	if (t >= rim || rim <= 1e-4)
		return 0.0;
	float u = clamp(t / rim, 1e-3, 1.0 - 1e-4);
	float om = 1.0 - u;
	float omp = pow(om, p);
	float oneMinus = max(1.0 - omp, 1e-5);
	float h = pow(oneMinus, 1.0 / p);
	float dhdu = pow(om, p - 1.0) * pow(oneMinus, 1.0 / p - 1.0);
	float slope = (hBevel / rim) * dhdu;
	float thetaI = atan(slope);
	float sinT = clamp(sin(thetaI) / max(ior, 1.001), 0.0, 0.9999);
	float thetaT = asin(sinT);
	float alpha = max(thetaI - thetaT, 0.0);
	float zEff = zBase + hBevel * h;

	return min(zEff * tan(alpha), maxDisp);
}

// a value from 0 to 1 in two 8-bit channels, and back
vec2 Pack16(float v)
{
	float hi = floor(v * 255.0) / 255.0;

	return vec2(hi, (v - hi) * 255.0);
}

float Unpack16(vec2 c)
{
	return c.x + c.y / 255.0;
}

float FrostLuma(vec2 at)
{
	return dot(Straight(texture2D(u_DiffuseMap, at)), LUMA);
}

// the screen's mean brightness in display units: the 3D view's, or the
// window's without one, drawn at MEAN_SIZE once a frame (RB_TakeScreenMean2D),
// each linear read where four texels meet taking their mean, so these
// take all of theirs (its alpha is the view's leftovers, not coverage)
float ScreenLuma()
{
	float y = 0.0;

	for (int i = 0; i < 16; i++)
	{
		for (int j = 0; j < 16; j++)
		{
			vec2 at = (2.0 * vec2(float(i), float(j)) + 1.0) / MEAN_SIZE;
			y += dot(texture2D(u_GlassScreenMap, at).rgb / u_ColorScale, LUMA);
		}
	}
	return clamp(y / 256.0, 0.0, 1.0);
}

// how much of a tint brings a backdrop whose brightness is y to its goal: a
// dark tint only darkens and a light one only lightens, so a backdrop
// already past the goal gets the least tint
float TintAmount(float y, vec3 tint, float goal)
{
	float ty = dot(tint, LUMA);
	float den = goal > ty ? max(y - ty, 0.02) : min(y - ty, -0.02);

	return clamp((y - goal) / den, u_GlassTint.x, u_GlassTint.y);
}

void main()
{
	vec2 halfSize = u_GlassBox.zw * 0.5;
	vec4 s1 = texture2D(u_GlassStateMap, u_GlassStateCoord + vec2(0.0, STATE_ROW));

	if (u_GlassPass == 1)
	{
		vec4 s0 = texture2D(u_GlassStateMap, u_GlassStateCoord);
		vec4 s2 = texture2D(u_GlassStateMap, u_GlassStateCoord + vec2(0.0, 2.0 * STATE_ROW));
		// the frost's brightness at five points of the shape
		vec2 c = (u_GlassBox.xy + halfSize) * u_InvTargetRes;
		vec2 o = halfSize * 0.5 * u_InvTargetRes;
		float y = (FrostLuma(c) + FrostLuma(c + o) + FrostLuma(c - o) +
			FrostLuma(c + vec2(o.x, -o.y)) + FrostLuma(c + vec2(-o.x, o.y))) * 0.2;
		float slow = y, tintY = y, screen = ScreenLuma();
		float light = y >= 0.55 ? 1.0 : 0.0;
		float look = light;

		if (u_GlassStart == 0 && s0.a > 0.5)
		{
			// the slow brightness only chooses light or dark, with two
			// thresholds, so a flash never flips it
			slow = Unpack16(s0.rg);
			slow += (y - slow) * u_GlassSmoothing.x;
			light = s0.b > 0.5 ? step(DARK_BELOW, slow) : step(LIGHT_ABOVE, slow);

			// the tint's brightness follows where more tint is needed,
			// brighter under a dark tint and darker under a light one: at
			// once for a flash, a jump since the frame before both under the
			// glass and across the screen, and quickly for a gentler change;
			// and eases back otherwise
			tintY = Unpack16(s1.rg);
			bool dark = u_GlassMode == 2 ? light < 0.5 : u_GlassMode == 0;
			float before = (s0.a - 0.6) / 0.4, screenBefore = Unpack16(s2.rg);
			float more = dark ? y - tintY : tintY - y;
			float jump = dark ? y - before : before - y;
			float screenJump = dark ? screen - screenBefore : screenBefore - screen;
			bool flash = jump > FLASH && screenJump > FLASH_SCREEN;
			tintY += (y - tintY) * (more > 0.0 ? (flash ? 1.0 : u_GlassSmoothing.z) : u_GlassSmoothing.y);

			// the look, 0 dark to 1 light, turns toward the choice at an
			// even pace, so a flip cross-fades
			look = Unpack16(s1.ba);
			look += clamp(light - look, -u_GlassSmoothing.w, u_GlassSmoothing.w);
		}

		// which of the glass's three texels this is; the first keeps this
		// frame's brightness, for the next frame's flash, from 0.6 up, so it
		// also says the texel is set, and the third the screen's
		float texel = floor(gl_FragCoord.y);
		if (texel >= 2.0)
			gl_FragColor = vec4(Pack16(screen), 0.0, 1.0);
		else if (texel >= 1.0)
			gl_FragColor = vec4(Pack16(tintY), Pack16(look));
		else
			gl_FragColor = vec4(Pack16(slow), light, 0.6 + 0.4 * clamp(y, 0.0, 1.0));
		return;
	}

	// the shape's own edge, and the bevel's shape, rounded at least as much as
	// the bevel is wide, so a square corner bends smoothly around instead of
	// creasing along its diagonal; a wobble's deformation taken back first,
	// and the bevel's normal brought forward through it
	vec2 q = gl_FragCoord.xy - (u_GlassBox.xy + halfSize);
	q = vec2(dot(u_GlassDeform.xy, q), dot(u_GlassDeform.zw, q));
	float minHalf = min(halfSize.x, halfSize.y);
	float r = CornerRadius(q, minHalf);
	float rim = min(u_GlassRim.x, minHalf);
	vec2 n, nb;
	float d = BoxDistance(q, halfSize, r, n);
	float db = BoxDistance(q, halfSize, min(max(r, rim), minHalf), nb);
	float coverage = clamp(0.5 - d, 0.0, 1.0);
	nb = normalize(vec2(u_GlassDeform.x * nb.x + u_GlassDeform.z * nb.y, u_GlassDeform.y * nb.x + u_GlassDeform.w * nb.y));

	// optional expanding click-origin refractive wave, faded near the edge so
	// refracted samples never step outside the pane's silhouette
	float rippleRim = 0.0;
	vec2 rippleUv = vec2(0.0);
	if (u_GlassRipple.w > 0.001)
	{
		vec2 fromClick = gl_FragCoord.xy - u_GlassRipple.xy;
		float rDist = length(fromClick);
		float waveWidth = max(u_GlassSpec.y * 22.0, 14.0);
		float ring = (rDist - u_GlassRipple.z) / waveWidth;
		float env = u_GlassRipple.w * exp(-ring * ring);
		vec2 rDir = rDist > 0.5 ? fromClick / rDist : vec2(0.0);
		rippleUv = -rDir * (ring * env * (waveWidth * 0.34)) * smoothstep(0.0, 12.0, -d) * u_InvTargetRes;
		rippleRim = env;
	}

	// in the bevel each pixel refracts inward along -nb by Snell's law, with
	// optional RGB dispersion; on the face (t >= rim) it reads its own place
	float t = max(-db, 0.0);
	float x = 1.0 - min(t / max(rim, 1e-4), 1.0);
	float lift = u_GlassSpec.w;
	vec3 c;
	if (t < rim && u_GlassOptics.y > 1.001)
	{
		float p = u_GlassOptics.x;
		float ior = u_GlassOptics.y;
		float zBase = u_GlassOptics.z * (1.0 + 0.45 * lift);
		float hBevel = u_GlassOptics.w;
		float dispSpread = u_GlassSpec.z;
		float maxDisp = max(2.0 * minHalf - t - 1.0, 0.0);

		if (dispSpread > 0.001)
		{
			float dR = SnellDisp(t, rim, p, max(1.005, ior - dispSpread), zBase, hBevel, maxDisp);
			float dG = SnellDisp(t, rim, p, ior, zBase, hBevel, maxDisp);
			float dB = SnellDisp(t, rim, p, ior + dispSpread, zBase, hBevel, maxDisp);
			c.r = Straight(texture2D(u_DiffuseMap, var_TexCoord - nb * dR * u_InvTargetRes + rippleUv)).r;
			c.g = Straight(texture2D(u_DiffuseMap, var_TexCoord - nb * dG * u_InvTargetRes + rippleUv)).g;
			c.b = Straight(texture2D(u_DiffuseMap, var_TexCoord - nb * dB * u_InvTargetRes + rippleUv)).b;
		}
		else
		{
			float disp = SnellDisp(t, rim, p, ior, zBase, hBevel, maxDisp);
			c = Straight(texture2D(u_DiffuseMap, var_TexCoord - nb * disp * u_InvTargetRes + rippleUv));
		}
	}
	else
	{
		c = Straight(texture2D(u_DiffuseMap, var_TexCoord + rippleUv));
	}

	vec3 cRaw = c;

	// the tint: as much as brings the backdrop's average from its tint
	// brightness to the goal, the dark look and the light one, mixed by the
	// state's look, which eases from one to the other as the choice flips
	float look = u_GlassMode == 2 ? smoothstep(0.0, 1.0, Unpack16(s1.ba)) : (u_GlassMode == 1 ? 1.0 : 0.0);
	float y = Unpack16(s1.rg);
	float darkAmount = TintAmount(y, u_GlassDarkColor, u_GlassTint.z);
	float lightAmount = TintAmount(y, u_GlassLightColor, u_GlassTint.w);
	c = c * (1.0 - mix(darkAmount, lightAmount, look)) +
		mix(darkAmount * u_GlassDarkColor, lightAmount * u_GlassLightColor, look);

	// the highlight: a thin specular line just inside the edge, steered by
	// live hover cursor proximity with caustic glint, world-lit arena rim
	// reflections, lift-boosted specular, click ripple flash, and press glow
	vec2 lightDir = u_GlassLight;
	float stroke = max(u_GlassSpec.y, 0.25);
	float edgeNorm = (max(-d, 0.0) - 0.55 * stroke) / (0.65 * stroke);
	float sharpRim = exp(-edgeNorm * edgeNorm);
	float bevelSheen = 0.08 * x * x;
	float hoverCaustic = 0.0;
	if (u_GlassHover.w > 0.001)
	{
		vec2 paneCenter = u_GlassBox.xy + halfSize;
		vec2 toPtr = u_GlassHover.xy - paneCenter;
		vec2 nPtr;
		float dPtr = BoxDistance(toPtr, halfSize, CornerRadius(toPtr, minHalf), nPtr);
		float prox = u_GlassHover.w * exp(-max(dPtr, 0.0) / max(u_GlassHover.z * 0.85, 1.0));
		float ptrLen = length(toPtr);
		if (ptrLen > 4.0)
		{
			vec2 ptrDir = toPtr / ptrLen;
			float steer = 0.55 * prox * smoothstep(4.0, 36.0, ptrLen);
			vec2 blended = mix(u_GlassLight, ptrDir, steer);
			float bLen = length(blended);
			if (bLen > 0.001)
				lightDir = blended / bLen;
		}
		vec2 gh = (gl_FragCoord.xy - u_GlassHover.xy) / u_GlassHover.z;
		float hSpot = u_GlassHover.w * exp(-dot(gh, gh));
		hoverCaustic = hSpot * (0.34 * sharpRim + 0.07 * bevelSheen);
	}

	float cMax = max(max(cRaw.r, cRaw.g), max(cRaw.b, 0.001));
	vec3 envChroma = mix(vec3(1.0), cRaw / cMax, clamp(cMax * 1.4, 0.0, 1.0));
	vec3 rimColor = mix(vec3(1.0), envChroma, 0.34);

	float l = dot(nb, lightDir);
	float lit = max(l, 0.0), away = max(-l, 0.0);
	float lobe = lit * lit * lit + 0.55 * away * away * away + u_GlassSpec.x;
	vec2 g = (gl_FragCoord.xy - u_GlassGlow.xy) / u_GlassGlow.z;
	float glow = u_GlassGlow.w * exp(-dot(g, g)) * (0.3 + 0.7 * min(sharpRim + bevelSheen, 1.0));
	float liftBoost = 1.0 + 0.18 * lift;
	float spec = u_GlassRim.y * liftBoost * lobe * sharpRim +
		u_GlassRim.y * (0.35 + 0.15 * lift) * lobe * bevelSheen +
		hoverCaustic + 0.55 * rippleRim * sharpRim + glow;
	c += (1.0 - c) * rimColor * clamp(spec, 0.0, 1.0);

	// optional dark hairline just inside the edge
	if (u_GlassRim.z > 0.001)
		c *= 1.0 - u_GlassRim.z * (1.0 - smoothstep(0.0, 1.5, -d));

	// premultiplied, by the shape's coverage, at the 2D's scale
	gl_FragColor = vec4(clamp(c, 0.0, 1.0) * u_ColorScale, 1.0) * coverage * u_Color;
}
