/* A gbm device that only remembers the DRM file descriptor it was made for. */
struct gbm_device {
	int fd;
};

struct gbm_device *gbm_create_device(int fd)
{
	struct gbm_device *device = malloc(sizeof(*device));
	if (device)
		device->fd = fd;
	return device;
}

int gbm_device_get_fd(struct gbm_device *device)
{
	return device->fd;
}

void gbm_device_destroy(struct gbm_device *device)
{
	free(device);
}

const char *gbm_device_get_backend_name(struct gbm_device *device)
{
	(void)device;
	return "wasm-linux-dumb";
}
