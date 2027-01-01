# kilons GLES2-style library

This is an offscreen OpenGL ES 2.0-style subset backed by
`system/gui/virgl_client` and `virgl_pipeline`. It renders through the
virtio-gpu virgl session and reads pixels back from the render target.
The library is offscreen. The Qt QPA bridge can present its default target
through the kilons compositor. The native EGL subset is described in
[ports/egl/README.md](../egl/README.md).

## Using the API

Build the standalone static library from the repository root.

```sh
make -C ports/gles2 KILONS=1
```

The archive is written to `ports/gles2/build/kilons/libkilons-gles2.a`.
It includes the existing virgl client and pipeline objects. Add
`ports/gles2/include` to the application include path and link the archive
with the kilons libc and startup objects. `BUILD_DIR`, `CC`, `AR` and
`CFLAGS` can be overridden. Running make without `KILONS=1` builds a
host archive. The target needs a working `/dev/gpu0`.

Alternatively, compile `gles2.c` and `glsl.c` with `system/gui/virgl_client.c` and
`system/gui/virgl_pipeline.c`, or link the latter two from the existing
`libkilons-virgl.a`. Compiling the library itself also requires
`system/gui` and the project `include` directory on the include path.
Avoid linking both copies of the virgl objects.

`kilons_gles2_create` opens a device session and creates a color/depth
target. Up to eight sessions can coexist. Select a context with
`kilons_gles2_make_current`; selection is thread-local. Serialize access
to each context. Passing NULL releases the selection. Destroy the context
to close the session. The underlying session must not be used in a forked
child. `kilons_gles2_resize` replaces the default target while retaining
GL objects. Resizing needs two free resource IDs temporarily.

The following example draws a solid triangle and reads its center. TGSI is
described below.

```c
#include <GLES2/gl2kilons.h>
#include <stdio.h>

static GLuint compile(GLenum stage, const char *source) {
    GLuint shader = glCreateShader(stage);
    glShaderSourceTGSIKILONS(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[160];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "%s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

int main(void) {
    const char *vs =
        "VERT\nDCL IN[0]\nDCL OUT[0], POSITION\n"
        "0: MOV OUT[0], IN[0]\n1: END\n";
    const char *fs =
        "FRAG\nDCL CONST[0]\nDCL OUT[0], COLOR\n"
        "0: MOV OUT[0], CONST[0]\n1: END\n";
    kilons_gles2_context *ctx = kilons_gles2_create(NULL, 64, 64);
    if (!ctx) { perror("kilons_gles2_create"); return 1; }
    kilons_gles2_make_current(ctx);
    GLuint v = compile(GL_VERTEX_SHADER, vs);
    GLuint f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) { kilons_gles2_destroy(ctx); return 1; }
    GLuint program = glCreateProgram();
    glAttachShader(program, v);
    glAttachShader(program, f);
    glBindAttribLocation(program, 0, "position");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[160];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "%s\n", log);
        kilons_gles2_destroy(ctx);
        return 1;
    }
    glDeleteShader(v);
    glDeleteShader(f);
    glUseProgram(program);
    glUniform4f(glGetUniformLocation(program, "u0"), 1, 0, 0, 1);
    const float xy[] = {-.8f, -.8f, .8f, -.8f, 0, .8f};
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof xy, xy, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    unsigned char rgba[4];
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    GLenum error = glGetError();
    if (!error) printf("%u %u %u %u\n", rgba[0], rgba[1], rgba[2], rgba[3]);
    glDeleteBuffers(1, &buffer);
    glDeleteProgram(program);
    glUseProgram(0);
    return kilons_gles2_destroy(ctx) < 0 || error != GL_NO_ERROR;
}
```

## GLSL and TGSI

`glShaderSource` compiles a bounded GLSL ES expression subset to TGSI.
It accepts `attribute`, `varying`, `uniform`, and the corresponding
`in` and `out` declarations, precision declarations, a single `main`,
initialized scalar and vector locals, assignments and component swizzles.
Supported types are float, vec2, vec3, vec4, mat4 uniforms and sampler2D.
Expressions support constructors, arithmetic, dot, texture2D/texture and
mat4-by-vec4 multiplication. Attribute names can be bound with
`glBindAttribLocation` before linking. Uniform and sampler names are
resolved with `glGetUniformLocation`.

The compiler reports unsupported syntax in the shader log. It does not
implement general control flow, user functions, arrays, structs,
preprocessing beyond #version, or full GLSL ES conformance. Linked stage
interfaces are checked for matching types. The renderer may defer final
shader compilation until the first draw.

## Shader extension

`GL_KILONS_shader_tgsi` supplies TGSI source through
`glShaderSourceTGSIKILONS`, using the same string and length arguments as
`glShaderSource`. This extension provides direct access to the TGSI backend.

* Begin vertex source with `VERT` and fragment source with `FRAG`.
  Include an `END` instruction. Each source may contain up to 3500 bytes.
* Declare vertex inputs individually with `DCL IN[n]` or as a range
  `DCL IN[a..b]`, with indices 0 through 7. Attribute index n supplies
  `IN[n]`. `glBindAttribLocation` associates a name with that index for
  `glGetAttribLocation` after linking. Names must be explicitly bound.
* Use `CONST[n]` for uniforms. The name `uN` maps to vector slot N in
  both stages, from 0 through 15. A `glUniform4f` writes one slot and
  `glUniformMatrix4fv` writes four consecutive slots per matrix in
  column-major order. Smaller vector setters zero the remaining components.
  Uniform arrays advance by one vector slot per element.
* For TGSI input, `glCompileShader` checks the stage header, END instruction
  and vertex input declarations. The virgl renderer parses the full TGSI
  when the program is linked. Host driver shader compilation and stage matching can
  occur on the first draw. Detailed host compiler logs and active-uniform
  reflection are unavailable. A renderer rejection or device failure can
  lose the context.

## Supported operations and limits

* Buffer objects support array and element-array bindings, data replacement
  and subdata. Generate names with `glGenBuffers` before binding. Each
  buffer is limited to 65536 bytes. Client-memory vertex and index arrays
  are unsupported.
* Eight vertex attributes support float, signed and unsigned byte, and
  signed and unsigned short data. Integer attributes may be normalized.
  Disabled attributes use their current constant values. Indexed draws
  accept unsigned byte and unsigned short indices. Points, lines, line
  strips, triangles, triangle strips and triangle fans are supported.
* State includes viewport, depth range, depth test/function/write mask,
  scissor, stencil testing and operations, and blending. Blend factors are limited to `ONE, ZERO` and
  `SRC_ALPHA, ONE_MINUS_SRC_ALPHA`. Color and depth clears are supported.
  Partial scissor clears use a draw because the virgl clear command ignores
  scissor.
* Readback supports `RGBA / UNSIGNED_BYTE` with bottom-left coordinates
  and pack alignment 1, 2, 4 or 8. Pixels outside the target are returned
  as zero. Row padding is left unchanged. Readback transfers the entire
  color resource from the renderer.
* Target dimensions are at most 1024 in either direction and at most
  262144 pixels in total. The device has eight resource IDs. Color and
  depth consume two, and constant attributes or partial clears can consume
  one additional internal buffer. At most six user buffers can have GPU
  storage simultaneously, or five after the internal buffer is allocated.
* Device or submission failure marks the context lost. `glGetError` reports
  `GL_CONTEXT_LOST_KHR` once. Destroy and recreate the context to recover.
  Commands are submitted immediately. `glFinish` synchronizes the color
  target by transferring it from the renderer.

The library supports user framebuffer objects with one RGBA color attachment
and an optional packed depth/stencil renderbuffer. Color can be a texture or
renderbuffer. Framebuffers can be switched, resized and deleted. The backend
requires matching attachment dimensions and a color attachment.

The library supports level-zero RGBA 2D textures, subimage updates,
nearest/linear filtering and clamp/repeat/mirrored-repeat wrapping.
Four texture units are exposed. Mipmaps, multisampling and the remaining
GLES entry points are outside this subset.
Textures and buffers share the device's resource limit.

## Host tests

From the repository root, build and run the device-model test on Linux with
a C11 compiler. GNU linker wrapping supplies the device operations.

```sh
cc -D_GNU_SOURCE -std=c11 -O2 -Wall -Wextra -Werror \
  -Iports/gles2/include -Isystem/gui -idirafter include \
  tests/host_gles2_test.c ports/gles2/gles2.c ports/gles2/glsl.c \
  system/gui/virgl_client.c system/gui/virgl_pipeline.c \
  -Wl,--wrap=open,--wrap=close,--wrap=ioctl -o /tmp/host_gles2_test
/tmp/host_gles2_test
```

With virglrenderer development files and a working EGL implementation,
run the same tests with real rendering and pixel assertions. Mesa software
rendering is suitable for a headless host.

```sh
cc -D_GNU_SOURCE -DGLES2_TEST_REAL -std=c11 -O2 -Wall -Wextra -Werror \
  -Iports/gles2/include -Isystem/gui -idirafter include \
  $(pkg-config --cflags virglrenderer) \
  tests/host_gles2_test.c ports/gles2/gles2.c ports/gles2/glsl.c \
  system/gui/virgl_client.c system/gui/virgl_pipeline.c \
  $(pkg-config --libs virglrenderer) \
  -Wl,--wrap=open,--wrap=close,--wrap=ioctl -o /tmp/host_gles2_virgl_test
LIBGL_ALWAYS_SOFTWARE=1 EGL_PLATFORM=surfaceless /tmp/host_gles2_virgl_test
```

The real-renderer test uses a host device adapter with the same resource
formats and command encoding as the client. It exercises clear, scissor,
depth, stencil, framebuffer switching, blending, viewport, GLSL compilation, texture sampling, indexed and non-indexed drawing, normalized and
constant attributes, uniforms, resource reuse and readback. It does not
exercise the kernel virtio-gpu device.
