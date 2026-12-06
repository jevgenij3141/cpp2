#ifdef VULKAN_BACKEND
#define VERTEX_INDEX gl_VertexIndex
#else
#define VERTEX_INDEX gl_VertexID
#endif

void main() {
    const vec2 vertices[3] = vec2[3](vec2(-1, -1), vec2(3, -1), vec2(-1, 3));
    gl_Position = vec4(vertices[VERTEX_INDEX], 0, 1);
}
