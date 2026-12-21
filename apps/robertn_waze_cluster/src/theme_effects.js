// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

/* Procedural side treatments for the full-screen cluster themes.  These are
 * deliberately self-contained GLSL ES 1.00 fragments.  Keeping the artwork
 * in one overlay per side avoids texture uploads on the MGU's render path. */

// Same order as the ID7 value list. Older profiles have no theme field.
const THEMES = ['original', 'classic', 'premium', 'minimal'];

const PREMIUM_Y = 104;
const PREMIUM_W = 377;
const PREMIUM_H = 422;

// Approximate occlusion measured in the iX3 D/E/F photos. Keep the larger
// reference patch unchanged so new photos can be compared to those frames.
const IX3_MASK = { x: 1422, y: 323, w: 185, h: 114 };
const PATCH = { x: 1400, y: 310, w: 215, h: 140 };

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

function premiumFs(right, x, stepped) {
    const mirror = right ? `${PREMIUM_W}.0-p.x` : 'p.x';
    const centre = right ? 'vec2(173.0,193.0)' : 'vec2(204.0,193.0)';
    const fill = right
        ? `float zero=0.3333;float lo=min(level,zero);float hi=max(level,zero);
 float fill=ring*valid*step(lo,t)*step(t,hi);vec3 gauge=mix(vec3(0.08,0.52,0.98),vec3(0.29,0.72,0.57),step(level,zero));`
        : `float fill=ring*valid*(1.0-smoothstep(level-0.010,level+0.010,t));
 vec3 gauge=mix(vec3(0.04,0.43,0.96),vec3(0.48,0.88,1.0),t);`;
    const blackCore = right && !stepped
        ? `vec2 delta=p-vec2(${PATCH.x-x}.0,${PATCH.y-PREMIUM_Y}.0);
 vec2 core=max(max(-delta,delta-vec2(${PATCH.w}.0,${PATCH.h}.0)),0.0);
 float shade=1.0-smoothstep(0.0,68.0,length(core));rgb=mix(rgb,vec3(0.0),shade);body=max(body,shade);`
        : '';

    return `precision mediump float;
varying vec2 v_uv;
uniform float u_level;
#define PI 3.14159265
${sideMain(right, x, PREMIUM_Y, PREMIUM_W, PREMIUM_H)}
 vec2 p=v_uv*vec2(${PREMIUM_W}.0,${PREMIUM_H}.0);vec2 q=vec2(${mirror},p.y);
 float d=q.x;d=min(d,${PREMIUM_W}.0-q.x);d=min(d,q.y);
 d=min(d,q.y+0.733*q.x-104.0);d=min(d,q.y+1.10*(${PREMIUM_W}.0-q.x)-108.0);
 d=min(d,800.0-q.y-1.178*q.x);d=min(d,${PREMIUM_H}.0-q.y);
 d=min(d,318.0+1.58*q.x-q.y);float body=smoothstep(-0.8,0.8,d);
 if(body<=0.0){gl_FragColor=vec4(0.0);return;}
 vec3 bg=mix(vec3(0.0),vec3(0.025,0.095,0.17),1.0-smoothstep(0.0,140.0,p.y));
 bg+=vec3(0.012,0.045,0.085)*smoothstep(0.0,145.0,q.x)*(1.0-smoothstep(150.0,300.0,q.x));
 float edge=1.0-smoothstep(0.0,2.2,d);vec3 rgb=bg+edge*vec3(0.26,0.72,1.0)*0.72;
 vec2 g=p-${centre};float r=length(g);float a=atan(-g.y,g.x);float top=step(0.0,a)*step(a,PI);
 float t=clamp(1.0-a/PI,0.0,1.0);float ring=top*(1.0-smoothstep(4.1,6.0,abs(r-152.0)));
 float ticks=top*(1.0-smoothstep(0.7,1.7,abs(r-140.0)));
 float tooth=1.0-smoothstep(0.10,0.24,abs(fract(t*42.0+0.5)-0.5));ticks*=tooth;
 rgb=mix(rgb,vec3(0.48,0.67,0.82),ring*0.42);rgb=mix(rgb,vec3(0.72,0.88,1.0),ticks*0.72);
 float valid=step(0.0,u_level);float level=clamp(u_level,0.0,1.0);
 ${fill}rgb=mix(rgb,gauge,fill);
 float marker=ring*valid*(1.0-smoothstep(0.004,0.014,abs(t-level)));
 rgb=mix(rgb,vec3(0.86,0.98,1.0),marker);
 float stem=top*(1.0-smoothstep(0.0,1.8,abs(r-152.0)))*smoothstep(0.0,0.055,min(t,1.0-t));
 rgb+=stem*vec3(0.08,0.27,0.43);
 ${blackCore}gl_FragColor=vec4(rgb,body);
}`;
}

function minimalFs(right, x, height, stepped) {
    // Keep the map visible even at the outer edge. The faster first ramp
    // supports the song and the slower ramp continues behind the gauges.
    const fade = stepped
        ? '0.72*smoothstep(0.0,160.0,e)+0.22*smoothstep(0.0,550.0,e)'
        : '0.92*smoothstep(0.0,235.0,e)+0.08*smoothstep(235.0,550.0,e)';
    const edge = right ? 'p.x' : '550.0-p.x';
    const power = right ? `
 vec2 g=p-vec2(170.0,351.0);float r=length(g);float a=atan(g.y,g.x);
 float sector=step(abs(a),0.855);float ring=sector*(1.0-smoothstep(2.5,4.5,abs(r-268.0)));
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

    return `precision mediump float;
varying vec2 v_uv;${uniform}
${sideMain(right, x, 0, 550, height)}
 vec2 p=v_uv*vec2(550.0,${height}.0);float e=${edge};
 float alpha=${fade};
 vec3 rgb=mix(vec3(0.008,0.032,0.065),vec3(0.0),smoothstep(110.0,520.0,p.y));
 rgb+=vec3(0.015,0.055,0.105)*(1.0-smoothstep(0.0,330.0,e));${power}
 ${blackCore}gl_FragColor=vec4(rgb,alpha);
}`;
}

/**
 * Returns the single overlay descriptor for one side of a theme.
 * Premium uses u_level on both sides.  Minimal uses it only on the right.
 */
function sideEffect(theme, right, height = 660, stepped = false) {
    right = !!right;
    const x = right ? 1370 : (theme === 'premium' ? 173 : 0);
    if (theme === 'premium') {
        return {
            x,
            y: PREMIUM_Y,
            w: PREMIUM_W,
            h: PREMIUM_H,
            fs: premiumFs(right, x, stepped)
        };
    }
    if (theme === 'minimal') {
        return {
            x,
            y: 0,
            w: 550,
            h: height,
            fs: minimalFs(right, x, height, stepped)
        };
    }
    return null;
}

module.exports = { THEMES, IX3_MASK, sideEffect, sideMain };
