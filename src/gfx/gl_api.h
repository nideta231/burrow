// Minimal OpenGL/GLES function loader shared by main and the self-test renderer.
#pragma once

#include <SDL3/SDL_opengles2.h>

namespace burrow {

struct GlApi {
    const GLubyte* (*GetString)(GLenum);
    void (*Viewport)(GLint, GLint, GLsizei, GLsizei);
    void (*ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (*Clear)(GLbitfield);
    void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
    void (*GenTextures)(GLsizei, GLuint*);
    void (*BindTexture)(GLenum, GLuint);
    void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    void (*TexParameteri)(GLenum, GLenum, GLint);
    void (*DeleteTextures)(GLsizei, const GLuint*);
    void (*GenFramebuffers)(GLsizei, GLuint*);
    void (*BindFramebuffer)(GLenum, GLuint);
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (*CheckFramebufferStatus)(GLenum);
    void (*DeleteFramebuffers)(GLsizei, const GLuint*);
    void (*PixelStorei)(GLenum, GLint);
    void (*Disable)(GLenum);
    void (*Enable)(GLenum);
    void (*BlendFunc)(GLenum, GLenum);

    bool load();
};

extern GlApi gl;

}  // namespace burrow
