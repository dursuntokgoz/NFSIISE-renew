#include "platform/gl_api.hpp"

#include <cstdlib>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

namespace nfs::platform {

bool GlApi::load(std::string& error)
{
    std::vector<const char*> missing;

#define NFS_LOAD_GL(field, proc)                                                \
    do                                                                          \
    {                                                                           \
        field = reinterpret_cast<decltype(field)>(SDL_GL_GetProcAddress(proc)); \
        if (field == nullptr)                                                   \
        {                                                                       \
            missing.push_back(proc);                                            \
        }                                                                       \
    } while (false)

    NFS_LOAD_GL(getString, "glGetString");
    NFS_LOAD_GL(getError, "glGetError");
    NFS_LOAD_GL(getIntegerv, "glGetIntegerv");

    NFS_LOAD_GL(viewport, "glViewport");
    NFS_LOAD_GL(scissor, "glScissor");
    NFS_LOAD_GL(clearColor, "glClearColor");
    NFS_LOAD_GL(clear, "glClear");

    NFS_LOAD_GL(enable, "glEnable");
    NFS_LOAD_GL(disable, "glDisable");
    NFS_LOAD_GL(blendFunc, "glBlendFunc");
    NFS_LOAD_GL(depthMask, "glDepthMask");
    NFS_LOAD_GL(depthFunc, "glDepthFunc");
    NFS_LOAD_GL(lineWidth, "glLineWidth");
    NFS_LOAD_GL(pixelStorei, "glPixelStorei");

    NFS_LOAD_GL(drawArrays, "glDrawArrays");

    NFS_LOAD_GL(genTextures, "glGenTextures");
    NFS_LOAD_GL(deleteTextures, "glDeleteTextures");
    NFS_LOAD_GL(activeTexture, "glActiveTexture");
    NFS_LOAD_GL(bindTexture, "glBindTexture");
    NFS_LOAD_GL(texImage2D, "glTexImage2D");
    NFS_LOAD_GL(texSubImage2D, "glTexSubImage2D");
    NFS_LOAD_GL(texParameteri, "glTexParameteri");

    NFS_LOAD_GL(createShader, "glCreateShader");
    NFS_LOAD_GL(shaderSource, "glShaderSource");
    NFS_LOAD_GL(compileShader, "glCompileShader");
    NFS_LOAD_GL(getShaderiv, "glGetShaderiv");
    NFS_LOAD_GL(getShaderInfoLog, "glGetShaderInfoLog");
    NFS_LOAD_GL(deleteShader, "glDeleteShader");

    NFS_LOAD_GL(createProgram, "glCreateProgram");
    NFS_LOAD_GL(attachShader, "glAttachShader");
    NFS_LOAD_GL(linkProgram, "glLinkProgram");
    NFS_LOAD_GL(getProgramiv, "glGetProgramiv");
    NFS_LOAD_GL(getProgramInfoLog, "glGetProgramInfoLog");
    NFS_LOAD_GL(deleteProgram, "glDeleteProgram");
    NFS_LOAD_GL(useProgram, "glUseProgram");

    NFS_LOAD_GL(getAttribLocation, "glGetAttribLocation");
    NFS_LOAD_GL(getUniformLocation, "glGetUniformLocation");
    NFS_LOAD_GL(uniform1i, "glUniform1i");
    NFS_LOAD_GL(uniform1f, "glUniform1f");
    NFS_LOAD_GL(uniform3f, "glUniform3f");
    NFS_LOAD_GL(uniformMatrix4fv, "glUniformMatrix4fv");

    NFS_LOAD_GL(vertexAttribPointer, "glVertexAttribPointer");
    NFS_LOAD_GL(enableVertexAttribArray, "glEnableVertexAttribArray");
    NFS_LOAD_GL(disableVertexAttribArray, "glDisableVertexAttribArray");

#define NFS_LOAD_GL_FRAMEBUFFER(field, coreProc, extProc)                             \
    do                                                                                \
    {                                                                                 \
        field = reinterpret_cast<decltype(field)>(SDL_GL_GetProcAddress(coreProc));   \
        if (field == nullptr)                                                         \
        {                                                                             \
            field = reinterpret_cast<decltype(field)>(SDL_GL_GetProcAddress(extProc)); \
        }                                                                             \
        if (field == nullptr)                                                         \
        {                                                                             \
            missing.push_back(coreProc);                                              \
        }                                                                             \
    } while (false)

    NFS_LOAD_GL_FRAMEBUFFER(genFramebuffers, "glGenFramebuffers", "glGenFramebuffersEXT");
    NFS_LOAD_GL_FRAMEBUFFER(bindFramebuffer, "glBindFramebuffer", "glBindFramebufferEXT");
    NFS_LOAD_GL_FRAMEBUFFER(framebufferTexture2D, "glFramebufferTexture2D", "glFramebufferTexture2DEXT");
    NFS_LOAD_GL_FRAMEBUFFER(genRenderbuffers, "glGenRenderbuffers", "glGenRenderbuffersEXT");
    NFS_LOAD_GL_FRAMEBUFFER(bindRenderbuffer, "glBindRenderbuffer", "glBindRenderbufferEXT");
    NFS_LOAD_GL_FRAMEBUFFER(renderbufferStorage, "glRenderbufferStorage", "glRenderbufferStorageEXT");
    NFS_LOAD_GL_FRAMEBUFFER(framebufferRenderbuffer, "glFramebufferRenderbuffer", "glFramebufferRenderbufferEXT");
    NFS_LOAD_GL_FRAMEBUFFER(checkFramebufferStatus, "glCheckFramebufferStatus", "glCheckFramebufferStatusEXT");
    NFS_LOAD_GL_FRAMEBUFFER(deleteFramebuffers, "glDeleteFramebuffers", "glDeleteFramebuffersEXT");
    NFS_LOAD_GL_FRAMEBUFFER(deleteRenderbuffers, "glDeleteRenderbuffers", "glDeleteRenderbuffersEXT");

#undef NFS_LOAD_GL_FRAMEBUFFER
#undef NFS_LOAD_GL

    /* Optional modern OpenGL / GLES 3.0 entry points; missing entries degrade gracefully. */
#define NFS_LOAD_GL_OPTIONAL(field, proc) \
    field = reinterpret_cast<decltype(field)>(SDL_GL_GetProcAddress(proc))

    NFS_LOAD_GL_OPTIONAL(getFloatv, "glGetFloatv");
    NFS_LOAD_GL_OPTIONAL(drawElements, "glDrawElements");
    NFS_LOAD_GL_OPTIONAL(texParameterf, "glTexParameterf");
    NFS_LOAD_GL_OPTIONAL(generateMipmap, "glGenerateMipmap");
    if (generateMipmap == nullptr)
    {
        NFS_LOAD_GL_OPTIONAL(generateMipmap, "glGenerateMipmapEXT");
    }

    NFS_LOAD_GL_OPTIONAL(uniform2f, "glUniform2f");
    NFS_LOAD_GL_OPTIONAL(uniform4f, "glUniform4f");

    NFS_LOAD_GL_OPTIONAL(genBuffers, "glGenBuffers");
    NFS_LOAD_GL_OPTIONAL(deleteBuffers, "glDeleteBuffers");
    NFS_LOAD_GL_OPTIONAL(bindBuffer, "glBindBuffer");
    NFS_LOAD_GL_OPTIONAL(bufferData, "glBufferData");
    NFS_LOAD_GL_OPTIONAL(bufferSubData, "glBufferSubData");

    NFS_LOAD_GL_OPTIONAL(genVertexArrays, "glGenVertexArrays");
    NFS_LOAD_GL_OPTIONAL(deleteVertexArrays, "glDeleteVertexArrays");
    NFS_LOAD_GL_OPTIONAL(bindVertexArray, "glBindVertexArray");

    NFS_LOAD_GL_OPTIONAL(renderbufferStorageMultisample, "glRenderbufferStorageMultisample");
    if (renderbufferStorageMultisample == nullptr)
    {
        NFS_LOAD_GL_OPTIONAL(renderbufferStorageMultisample, "glRenderbufferStorageMultisampleEXT");
    }
    NFS_LOAD_GL_OPTIONAL(blitFramebuffer, "glBlitFramebuffer");
    if (blitFramebuffer == nullptr)
    {
        NFS_LOAD_GL_OPTIONAL(blitFramebuffer, "glBlitFramebufferEXT");
    }
    NFS_LOAD_GL_OPTIONAL(drawBuffers, "glDrawBuffers");

#undef NFS_LOAD_GL_OPTIONAL

    /* glClearDepth is desktop-only, glClearDepthf is the ES2 spelling. */
    clearDepth = reinterpret_cast<decltype(clearDepth)>(SDL_GL_GetProcAddress("glClearDepth"));
    clearDepthf = reinterpret_cast<decltype(clearDepthf)>(SDL_GL_GetProcAddress("glClearDepthf"));

    if (!missing.empty())
    {
        error = "missing OpenGL entry points:";
        for (const char* name : missing)
        {
            error += ' ';
            error += name;
        }
        return false;
    }

    /* Detect GL version and optional rendering capabilities. */
    majorVersion = 2;
    minorVersion = 0;
    if (getString != nullptr)
    {
        const GLubyte* versionBytes = getString(GL_VERSION);
        if (versionBytes != nullptr)
        {
            const std::string versionStr(reinterpret_cast<const char*>(versionBytes));
            const std::size_t firstDigit = versionStr.find_first_of("0123456789");
            if (firstDigit != std::string::npos)
            {
                const std::size_t dot = versionStr.find('.', firstDigit);
                if (dot != std::string::npos && dot + 1 < versionStr.size())
                {
                    majorVersion = std::atoi(versionStr.substr(firstDigit, dot - firstDigit).c_str());
                    minorVersion = std::atoi(versionStr.substr(dot + 1).c_str());
                }
            }
        }
    }

    hasMipmapGeneration = generateMipmap != nullptr;
    hasVao = genVertexArrays != nullptr && deleteVertexArrays != nullptr && bindVertexArray != nullptr;
    hasFloatTextures = majorVersion >= 3;
    hasDepthTexture = majorVersion >= 3 ||
                      SDL_GL_ExtensionSupported("GL_ARB_depth_texture") ||
                      SDL_GL_ExtensionSupported("GL_OES_depth_texture");

    maxSamples = 0;
    hasMsaa = false;
    if (renderbufferStorageMultisample != nullptr && blitFramebuffer != nullptr && getIntegerv != nullptr)
    {
        constexpr GLenum MAX_SAMPLES_PNAME = 0x8D57;
        GLint queriedSamples = 0;
        getIntegerv(MAX_SAMPLES_PNAME, &queriedSamples);
        if (queriedSamples >= 2)
        {
            maxSamples = static_cast<int>(queriedSamples);
            hasMsaa = true;
        }
    }

    hasAnisotropy = false;
    maxAnisotropy = 1.0F;
    if (texParameterf != nullptr && getFloatv != nullptr &&
        (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic") ||
         SDL_GL_ExtensionSupported("GL_ARB_texture_filter_anisotropic")))
    {
        constexpr GLenum MAX_ANISOTROPY_PNAME = 0x84FF;
        GLfloat queried = 1.0F;
        getFloatv(MAX_ANISOTROPY_PNAME, &queried);
        if (queried > 1.0F)
        {
            hasAnisotropy = true;
            maxAnisotropy = queried;
        }
    }

    return true;
}

}
