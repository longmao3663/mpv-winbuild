#version 450
// Full-screen triangle on a positive-height viewport; origin is upper left in the fragment shader.
void main() {
    const vec2 corners[3] = vec2[3](vec2(-1.0,-1.0),vec2(3.0,-1.0),vec2(-1.0,3.0));
    gl_Position = vec4(corners[gl_VertexIndex],0.0,1.0);
}
