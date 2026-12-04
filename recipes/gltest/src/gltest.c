/*
 * gltest: OpenGL ES in software (Mesa softpipe) on Wasm Linux.
 *
 * Opens the DRM device through GBM, creates an EGL display and an OpenGL ES 2
 * context, prints what the driver reports, draws a triangle into an offscreen
 * framebuffer and checks the pixels, then times full-screen draws.
 *
 *   gltest [width height]   (default 256x256)
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <fcntl.h>
#include <gbm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *vertex_src =
	"attribute vec2 pos;\n"
	"attribute vec3 color;\n"
	"varying vec3 v_color;\n"
	"void main() { v_color = color; gl_Position = vec4(pos, 0.0, 1.0); }\n";
static const char *fragment_src =
	"precision mediump float;\n"
	"varying vec3 v_color;\n"
	"void main() { gl_FragColor = vec4(v_color, 1.0); }\n";

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok = 0;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "gltest: shader: %s\n", log);
		exit(1);
	}
	return s;
}

int main(int argc, char **argv)
{
	int w = argc > 2 ? atoi(argv[1]) : 256, h = argc > 2 ? atoi(argv[2]) : 256;
	int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		perror("gltest: /dev/dri/card0");
		return 1;
	}
	struct gbm_device *gbm = gbm_create_device(fd);
	if (!gbm) {
		fprintf(stderr, "gltest: gbm_create_device failed\n");
		return 1;
	}
	printf("gltest: gbm backend %s\n", gbm_device_get_backend_name(gbm));

	EGLDisplay dpy = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
	EGLint major, minor;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) {
		fprintf(stderr, "gltest: no EGL display (0x%x)\n", eglGetError());
		return 1;
	}
	printf("gltest: EGL %d.%d, %s\n", major, minor, eglQueryString(dpy, EGL_VENDOR));
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ctx_attribs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ctx_attribs);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		fprintf(stderr, "gltest: no OpenGL ES context (0x%x)\n", eglGetError());
		return 1;
	}
	printf("gltest: GL_RENDERER %s\n", (const char *)glGetString(GL_RENDERER));
	printf("gltest: GL_VERSION %s\n", (const char *)glGetString(GL_VERSION));

	GLuint tex, fbo;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "gltest: framebuffer incomplete\n");
		return 1;
	}

	GLuint prog = glCreateProgram();
	glAttachShader(prog, shader(GL_VERTEX_SHADER, vertex_src));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER, fragment_src));
	glBindAttribLocation(prog, 0, "pos");
	glBindAttribLocation(prog, 1, "color");
	glLinkProgram(prog);
	glUseProgram(prog);

	/* A red triangle covering the middle, on blue. */
	static const GLfloat verts[] = { -0.8f, -0.8f, 0.8f, -0.8f, 0.0f, 0.8f };
	static const GLfloat colors[] = { 1, 0, 0, 1, 0, 0, 1, 0, 0 };
	glViewport(0, 0, w, h);
	glClearColor(0, 0, 1, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, verts);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 0, colors);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	unsigned char center[4], corner[4];
	glReadPixels(w / 2, h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center);
	glReadPixels(2, h - 3, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner);
	printf("gltest: center %d,%d,%d corner %d,%d,%d\n", center[0], center[1], center[2],
	       corner[0], corner[1], corner[2]);
	int ok = center[0] > 200 && center[2] < 50 && corner[2] > 200 && corner[0] < 50;

	/* Full-framebuffer triangles: how fast software rendering is here. */
	static const GLfloat full[] = { -1, -1, 3, -1, -1, 3 };
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, full);
	glFinish();
	double t0 = now();
	int frames = 0;
	while (now() - t0 < 2.0) {
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glFinish();
		frames++;
	}
	double secs = now() - t0;
	printf("gltest: %d full %dx%d draws in %.1f s (%.1f per second, %.1f Mpixel/s)\n", frames, w, h,
	       secs, frames / secs, frames * (double)w * h / secs / 1e6);
	printf("gltest: %s\n", ok ? "triangle OK" : "triangle WRONG");

	eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(dpy, ctx);
	eglTerminate(dpy);
	gbm_device_destroy(gbm);
	close(fd);
	return ok ? 0 : 1;
}
