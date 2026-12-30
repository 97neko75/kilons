/* Exercise the kilons GLES-style API against the guest virgl device. */
#include <GLES2/gl2kilons.h>
#include <stdio.h>
#include <stdlib.h>

static GLuint compile_shader(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[160];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "shader: %s\n", log);
        return 0;
    }
    return shader;
}

int main(void)
{
    static const char *vs =
        "attribute vec4 position; varying vec2 uv;\n"
        "void main() { gl_Position = position; uv = position.xy; }\n";
    static const char *fs =
        "precision mediump float; varying vec2 uv; uniform sampler2D image;\n"
        "void main() { gl_FragColor = texture2D(image, uv); }\n";
    const float vertices[] = {-.8f,-.8f,0,1, .8f,-.8f,0,1, 0,.8f,0,1};
    const unsigned char green[] = {0,255,0,255}, red[] = {255,0,0,255};
    unsigned char pixel[4] = {0};
    GLuint vertex = 0, fragment = 0, program = 0, buffer = 0, texture = 0;
    GLuint framebuffer = 0, depth_stencil = 0;
    GLint linked = 0;
    int result = 1;
    kilons_gles2_context *ctx = kilons_gles2_create(NULL, 64, 64);
    if (!ctx) {
        perror("glestest: /dev/gpu0");
        return 1;
    }
    kilons_gles2_make_current(ctx);
    vertex = compile_shader(GL_VERTEX_SHADER, vs);
    fragment = compile_shader(GL_FRAGMENT_SHADER, fs);
    if (!vertex || !fragment) goto done;
    program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glBindAttribLocation(program, 0, "position");
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[160];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "program: %s\n", log);
        goto done;
    }
    glUseProgram(program);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, green);
    glUniform1i(glGetUniformLocation(program, "image"), 0);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    if (glGetError() || pixel[0] > 2 || pixel[1] < 253 || pixel[2] > 2 || pixel[3] < 253)
        goto done;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, red);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    if (glGetError() || pixel[0] < 253 || pixel[1] > 2 || pixel[2] > 2 || pixel[3] < 253)
        goto done;
    /* Render to a texture and verify that switching back preserves both targets. */
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glGenRenderbuffers(1, &depth_stencil);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_stencil);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                              GL_RENDERBUFFER, depth_stencil);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) goto done;
    glClearColor(0, 0, 1, 1);
    glClearStencil(7);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    if (glGetError() || pixel[0] > 2 || pixel[1] > 2 || pixel[2] < 253 || pixel[3] < 253)
        goto done;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    if (glGetError() || pixel[0] < 253 || pixel[1] > 2 || pixel[2] > 2 || pixel[3] < 253)
        goto done;
    result = 0;
done:
    if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
    if (depth_stencil) glDeleteRenderbuffers(1, &depth_stencil);
    if (buffer) glDeleteBuffers(1, &buffer);
    if (texture) glDeleteTextures(1, &texture);
    if (program) { glUseProgram(0); glDeleteProgram(program); }
    if (vertex) glDeleteShader(vertex);
    if (fragment) glDeleteShader(fragment);
    if (kilons_gles2_destroy(ctx) < 0) result = 1;
    if (result) fprintf(stderr, "glestest: texture readback FAIL\n");
    else puts("kilons GLES GLSL texture readback PASS");
    return result;
}
