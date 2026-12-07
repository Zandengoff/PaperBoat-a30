/*
 * a30-glshims.c -- Miyoo A30 GLES3 -> GLES2 compatibility shims.
 *
 * The A30's Mali GPU exposes OpenGL ES 2.0 only: libMali.so has no core ES3
 * entry points (glGenVertexArrays, glBindVertexArray, glBlitFramebuffer, ...).
 * libultraship's GLES backend still references a handful of them, so the final
 * link fails with "undefined reference".  The object files are already built;
 * this file provides the missing symbols so the executable links.
 *
 * The vertex-array and multisample entry points are forwarded to the OES/EXT
 * variants the driver does export.  The rest degrade to no-ops: MSAA is
 * effectively disabled on this GPU (GL_MAX_SAMPLES is not an ES2 query, so
 * msaa_level <= 1), and GLES2 has no sampler objects (texture parameters are
 * set directly).
 */
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <math.h>

/*
 * glibc 2.28's libm exports logf/powf at GLIBC_2.27 (new implementations) but
 * keeps the old GLIBC_2.4 versions as compat symbols.  The A30 runs glibc
 * 2.23, so a straight link records a GLIBC_2.27 requirement and the loader
 * refuses to start the binary.  These wrappers route through the double
 * routines (log/pow are still GLIBC_2.4) so the binary only needs <= 2.23.
 */
float logf(float x) {
    return (float)log((double)x);
}

float powf(float x, float y) {
    return (float)pow((double)x, (double)y);
}

void glGenVertexArrays(GLsizei n, GLuint* arrays) {
    glGenVertexArraysOES(n, arrays);
}

void glBindVertexArray(GLuint array) {
    glBindVertexArrayOES(array);
}

void glDeleteVertexArrays(GLsizei n, const GLuint* arrays) {
    glDeleteVertexArraysOES(n, arrays);
}

void glRenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum internalformat,
                                      GLsizei width, GLsizei height) {
    glRenderbufferStorageMultisampleEXT(target, samples, internalformat, width, height);
}

void glBindSampler(GLuint unit, GLuint sampler) {
    /* GLES2 has no sampler objects; binding sampler 0 is the default state. */
    (void)unit;
    (void)sampler;
}

void glReadBuffer(GLenum mode) {
    /* GLES2 always reads from the bound framebuffer's color attachment. */
    (void)mode;
}

void glBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                       GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
                       GLbitfield mask, GLenum filter) {
    /* No ES3 blit on Mali-400; only reached for MSAA resolve / fb copy. */
    (void)srcX0;
    (void)srcY0;
    (void)srcX1;
    (void)srcY1;
    (void)dstX0;
    (void)dstY0;
    (void)dstX1;
    (void)dstY1;
    (void)mask;
    (void)filter;
}
