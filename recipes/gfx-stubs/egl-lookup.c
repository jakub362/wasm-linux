/* Functions by name: libepoxy's replacement for dlsym() on Wasm Linux. */
void *wl_gl_symbol(const char *name)
{
	for (unsigned i = 0; i < sizeof(wl_gl_symbols) / sizeof(wl_gl_symbols[0]); i++) {
		if (strcmp(wl_gl_symbols[i].name, name) == 0)
			return (void *)wl_gl_symbols[i].fn;
	}
	return 0;
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *procname)
{
	return (__eglMustCastToProperFunctionPointerType)wl_gl_symbol(procname);
}

/* No display: the client extensions say which display types there could be
 * (libepoxy only calls eglGetPlatformDisplayEXT if they include it), and
 * eglGetPlatformDisplayEXT then returns EGL_NO_DISPLAY. */
const char *eglQueryString(EGLDisplay dpy, EGLint name)
{
	if (dpy == EGL_NO_DISPLAY && name == EGL_EXTENSIONS)
		return "EGL_EXT_platform_base EGL_KHR_platform_gbm EGL_MESA_platform_gbm";
	if (dpy == EGL_NO_DISPLAY && name == EGL_VERSION)
		return "1.5";
	return 0;
}
