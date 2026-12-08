#version 450
// Soft HDR particle sprites. Set the pipeline blend to ONE / ONE for sparks and embers;
// use ONE / ONE_MINUS_SRC_ALPHA for debris if the host batches by material kind.
layout(location=0) in vec2 particleUv;
layout(location=1) in vec4 particleColor;
layout(location=2) in float particleFade;
layout(location=0) out vec4 outColor;
void main(){
    vec2 p=particleUv*2.0-1.0;
    float r2=dot(p,p);
    if(r2>1.0) discard;
    float core=exp(-r2*5.5), halo=exp(-r2*2.0);
    float a=clamp((core*0.76+halo*0.24)*particleFade*particleColor.a,0.0,1.0);
    outColor=vec4(particleColor.rgb*a,a);
}
