// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

// The two fades leave the central navigation corridor free.
const SIDE_W = 550;

// Approximate occlusion measured in the iX3 D/E/F photos. Keep the larger
// reference patch unchanged so new photos can be compared to those frames.
const IX3_MASK = { x: 1422, y: 323, w: 185, h: 114 };
const PATCH = { x: 1400, y: 310, w: 215, h: 140 };

// A 16-bit mediump float ends at 65504, below the square of the power
// arc's 268 px radius. Ask for highp, and measure the arc in radii so a
// GPU without highp still draws it.
const PRECISION = `#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
`;

// D exposes the live map. B/C/E/F paint the same opaque checker.
function sideMain(right, x, y, w, h) {
    if (!right) return 'void main(){';
    return `uniform float u_panelProbe;
void main(){
 if(u_panelProbe>0.5){
  vec2 at=v_uv*vec2(${w}.0,${h}.0)-vec2(${PATCH.x-x}.0,${PATCH.y-y}.0);
  vec2 size=vec2(${PATCH.w}.0,${PATCH.h}.0);
  if(at.x>=0.0&&at.x<size.x&&at.y>=0.0&&at.y<size.y){
   if(u_panelProbe<1.5){gl_FragColor=vec4(0.0);return;}
   vec2 edgeDist=min(at,size-at);
   float check=mod(floor(at.x/20.0)+floor(at.y/20.0),2.0);
   vec3 tile=mix(vec3(0.02,0.67,0.88),vec3(0.36,0.15,0.65),check);
   gl_FragColor=vec4(min(edgeDist.x,edgeDist.y)<3.0?vec3(1.0):tile,1.0);
   return;
  }
 }`;
}

function minimalFs(right, x, height, stepped) {
    // Keep the map visible even at the outer edge. The faster first ramp
    // supports the song and the slower ramp continues behind the gauges.
    const fade = stepped
        ? '0.72*smoothstep(0.0,160.0,e)+0.22*smoothstep(0.0,550.0,e)'
        : '0.92*smoothstep(0.0,235.0,e)+0.08*smoothstep(235.0,550.0,e)';
    const edge = right ? 'p.x' : `${SIDE_W}.0-p.x`;
    // A soft shoulder under the range and song reduces interference
    // from road labels. Keep it mirrored and clear of the map centre.
    const contrast = stepped ? `
 float support=smoothstep(275.0,350.0,p.y)*(1.0-smoothstep(565.0,646.0,p.y));
 float weight=smoothstep(0.0,110.0,e)*(1.0-smoothstep(180.0,440.0,e));
 alpha=mix(alpha,0.95,0.46*support*weight);` : '';
    const power = right ? `
 vec2 g=p-vec2(170.0,351.0);float r=length(g/268.0);float a=atan(g.y,g.x);
 float sector=step(abs(a),0.855);float ring=sector*(1.0-smoothstep(2.5,4.5,abs(r-1.0)*268.0));
 float t=clamp((a+0.855)/1.710,0.0,1.0);float valid=step(0.0,u_level);
 float level=clamp(u_level,0.0,1.0);float zero=0.3333;vec3 pc=mix(vec3(0.08,0.53,0.97),vec3(0.27,0.65,0.54),step(level,zero));
 vec3 base=vec3(0.56,0.68,0.78);rgb=mix(rgb,base,ring*0.50);
 float lo=min(level,zero);float hi=max(level,zero);float fill=ring*valid*step(lo,t)*step(t,hi);rgb=mix(rgb,pc,fill);
 float mark=ring*valid*(1.0-smoothstep(0.005,0.018,abs(t-level)));rgb=mix(rgb,vec3(0.91,0.99,1.0),mark);`
        : '';
    const uniform = right ? 'uniform float u_level;' : '';
    const blackCore = right && !stepped
        ? `vec2 core=(p-vec2(${(IX3_MASK.x+IX3_MASK.w/2-x).toFixed(1)},${(IX3_MASK.y+IX3_MASK.h/2).toFixed(1)}))*vec2(1.0,1.5);
 float shade=(1.0-smoothstep(176.0,344.0,length(core)))*smoothstep(0.0,29.0,e);
 rgb=mix(rgb,vec3(0.0),shade);alpha=max(alpha,shade);`
        : '';

    return `${PRECISION}varying vec2 v_uv;${uniform}
${sideMain(right, x, 0, SIDE_W, height)}
 vec2 p=v_uv*vec2(${SIDE_W}.0,${height}.0);float e=${edge};
 float alpha=${fade};${contrast}
 vec3 rgb=mix(vec3(0.008,0.032,0.065),vec3(0.0),smoothstep(110.0,520.0,p.y));
 rgb+=vec3(0.015,0.055,0.105)*(1.0-smoothstep(0.0,330.0,e));${power}
 ${blackCore}gl_FragColor=vec4(rgb,alpha);
}`;
}

function sideEffect(right, height = 660, stepped = false) {
    const x = right ? 1920 - SIDE_W : 0;
    return { x, y: 0, w: SIDE_W, h: height, fs: minimalFs(right, x, height, stepped) };
}

module.exports = { SIDE_W, IX3_MASK, sideEffect };
