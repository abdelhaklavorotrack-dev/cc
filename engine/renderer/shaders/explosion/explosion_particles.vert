#version 450
// Instanced billboard particles. Host packs each live ExplosionParticle as position.xyz,
// color.rgba, size, age/lifetime; viewProjection is supplied by the renderer.
layout(location=0) in vec2 inCorner;
layout(location=1) in vec3 inPosition;
layout(location=2) in vec4 inColor;
layout(location=3) in vec2 inSizeAge;
layout(set=1,binding=0,std140) uniform ParticleView {
    mat4 viewProjection;
    vec4 cameraRight;
    vec4 cameraUp;
    vec4 viewport;
} pv;
layout(location=0) out vec2 particleUv;
layout(location=1) out vec4 particleColor;
layout(location=2) out float particleFade;
void main(){
    float size=max(inSizeAge.x,0.0);
    vec3 world=inPosition+pv.cameraRight.xyz*(inCorner.x*size)+pv.cameraUp.xyz*(inCorner.y*size);
    gl_Position=pv.viewProjection*vec4(world,1.0);
    particleUv=inCorner*0.5+0.5;
    particleColor=inColor;
    particleFade=clamp(1.0-inSizeAge.y,0.0,1.0);
}
