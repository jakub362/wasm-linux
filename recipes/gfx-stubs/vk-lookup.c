/* Functions by name. KWin's Vulkan context gets every function through
 * vkGetInstanceProcAddr, and each one it gets fails like the rest (so
 * vkCreateInstance returns VK_ERROR_INITIALIZATION_FAILED: no Vulkan here). */
static PFN_vkVoidFunction wl_vk_lookup(const char *name)
{
	if (!name)
		return 0;
	for (unsigned i = 0; i < sizeof(wl_vk_symbols) / sizeof(wl_vk_symbols[0]); i++) {
		if (strcmp(wl_vk_symbols[i].name, name) == 0)
			return wl_vk_symbols[i].fn;
	}
	return 0;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *pName)
{
	(void)instance;
	return wl_vk_lookup(pName);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *pName)
{
	(void)device;
	return wl_vk_lookup(pName);
}
