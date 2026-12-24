// SPDX-License-Identifier: GPL-2.0
/*
 * The clock's first picture by the GPU, in memory only:
 *
 *   first <out.ppm> [triangle]
 *
 * Fills 256x256 pixels with one colour, or draws a triangle on it, copies the result
 * into a buffer, checks it, and saves it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>
#include "vert.h"
#include "frag.h"

#define N 256
#define DO(call) do { VkResult r_ = (call); if (r_) { printf("%s: error %d\n", #call, r_); return 1; } } while (0)

static VkPhysicalDevice gpu;
static VkDevice dev;

static uint32_t memory_type(uint32_t allowed, VkMemoryPropertyFlags want)
{
	VkPhysicalDeviceMemoryProperties p;

	vkGetPhysicalDeviceMemoryProperties(gpu, &p);
	for (uint32_t i = 0; i < p.memoryTypeCount; i++)
		if (allowed >> i & 1 && (p.memoryTypes[i].propertyFlags & want) == want)
			return i;
	return 0;
}

static VkShaderModule shader(const uint32_t *code, size_t size)
{
	VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code };
	VkShaderModule m = 0;

	vkCreateShaderModule(dev, &ci, NULL, &m);
	return m;
}

int main(int argc, char **argv)
{
	int triangle = argc > 2;
	struct timespec a, b;

	setvbuf(stdout, NULL, _IONBF, 0);
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance inst;
	DO(vkCreateInstance(&ici, NULL, &inst));
	uint32_t n = 1;
	VkResult r = vkEnumeratePhysicalDevices(inst, &n, &gpu);
	if ((r && r != VK_INCOMPLETE) || !n) {
		printf("no GPU found (%d)\n", r);
		return 1;
	}
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(gpu, &props);
	printf("GPU: %s\n", props.deviceName);
	if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
		printf("that is the processor, not the GPU\n");
		return 1;
	}

	float one = 1;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &one };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
	DO(vkCreateDevice(gpu, &dci, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue(dev, 0, 0, &queue);

	VkImageCreateInfo img = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
		.format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { N, N, 1 }, .mipLevels = 1, .arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
	VkImage image;
	DO(vkCreateImage(dev, &img, NULL, &image));
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(dev, image, &req);
	VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
		.memoryTypeIndex = memory_type(req.memoryTypeBits, 0) };
	VkDeviceMemory image_mem, buffer_mem;
	DO(vkAllocateMemory(dev, &mai, NULL, &image_mem));
	DO(vkBindImageMemory(dev, image, image_mem, 0));
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = N * N * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkBuffer buffer;
	DO(vkCreateBuffer(dev, &bci, NULL, &buffer));
	vkGetBufferMemoryRequirements(dev, buffer, &req);
	mai.allocationSize = req.size;
	mai.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	DO(vkAllocateMemory(dev, &mai, NULL, &buffer_mem));
	DO(vkBindBufferMemory(dev, buffer, buffer_mem, 0));
	unsigned char *px;
	DO(vkMapMemory(dev, buffer_mem, 0, VK_WHOLE_SIZE, 0, (void **)&px));
	memset(px, 0x55, N * N * 4);

	VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = img.format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	DO(vkCreateImageView(dev, &vci, NULL, &view));
	VkAttachmentDescription att = { .format = img.format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
	VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref };
	VkRenderPassCreateInfo rci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub };
	VkRenderPass pass;
	DO(vkCreateRenderPass(dev, &rci, NULL, &pass));
	VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1, .pAttachments = &view, .width = N, .height = N, .layers = 1 };
	VkFramebuffer fb;
	DO(vkCreateFramebuffer(dev, &fci, NULL, &fb));

	VkPipeline pipe = 0;
	if (triangle) {
		VkPipelineLayoutCreateInfo lci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
		VkPipelineLayout layout;
		DO(vkCreatePipelineLayout(dev, &lci, NULL, &layout));
		VkPipelineShaderStageCreateInfo st[2] = {
			{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = shader(vert_spv, sizeof(vert_spv)), .pName = "main" },
			{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = shader(frag_spv, sizeof(frag_spv)), .pName = "main" } };
		VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
		VkViewport vp = { 0, 0, N, N, 0, 1 };
		VkRect2D sc = { { 0, 0 }, { N, N } };
		VkPipelineViewportStateCreateInfo vs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
		VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1 };
		VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
		VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 15 };
		VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba };
		VkGraphicsPipelineCreateInfo gp = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
			.pInputAssemblyState = &ia, .pViewportState = &vs, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout, .renderPass = pass };
		DO(vkCreateGraphicsPipelines(dev, 0, 1, &gp, NULL, &pipe));
		printf("shaders are ready\n");
	}

	VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandPool pool;
	DO(vkCreateCommandPool(dev, &pci, NULL, &pool));
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 2 };
	VkCommandBuffer cmd[2];
	DO(vkAllocateCommandBuffers(dev, &cai, cmd));
	VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	VkClearValue clear = { .color = { .float32 = { 0.2f, 0.4f, 0.6f, 1.0f } } };	/* 51, 102, 153 */
	VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = fb, .renderArea = { { 0, 0 }, { N, N } }, .clearValueCount = 1, .pClearValues = &clear };
	DO(vkBeginCommandBuffer(cmd[0], &begin));
	vkCmdBeginRenderPass(cmd[0], &rb, VK_SUBPASS_CONTENTS_INLINE);
	if (pipe) {
		vkCmdBindPipeline(cmd[0], VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		vkCmdDraw(cmd[0], 3, 1, 0, 0);
	}
	vkCmdEndRenderPass(cmd[0]);
	DO(vkEndCommandBuffer(cmd[0]));
	DO(vkBeginCommandBuffer(cmd[1], &begin));
	VkBufferImageCopy copy = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { N, N, 1 } };
	vkCmdCopyImageToBuffer(cmd[1], image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
	DO(vkEndCommandBuffer(cmd[1]));

	VkFenceCreateInfo fe = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	for (int i = 0; i < 2; i++) {		/* draw, then fetch the result */
		VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd[i] };
		VkFence fence;
		DO(vkCreateFence(dev, &fe, NULL, &fence));
		clock_gettime(CLOCK_MONOTONIC, &a);
		DO(vkQueueSubmit(queue, 1, &si, fence));
		r = vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull);
		clock_gettime(CLOCK_MONOTONIC, &b);
		printf("%s: %s after %.2f ms\n", i ? "copying" : "drawing", r == VK_SUCCESS ? "done" : r == VK_TIMEOUT ? "NOT done" : "failed",
		       (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6);
		if (r)
			return 1;
	}

	int background = 0, other = 0, untouched = 0;
	for (int i = 0; i < N * N; i++) {
		unsigned char *p = px + 4 * i;

		if (abs(p[0] - 51) < 2 && abs(p[1] - 102) < 2 && abs(p[2] - 153) < 2)
			background++;
		else if (p[0] == 0x55 && p[1] == 0x55 && p[2] == 0x55)
			untouched++;
		else
			other++;
	}
	printf("pixels: %d background, %d others, %d never written, of %d\n", background, other, untouched, N * N);
	FILE *f = fopen(argc > 1 ? argv[1] : "/tmp/first.ppm", "wb");
	if (f) {
		fprintf(f, "P6\n%d %d\n255\n", N, N);
		for (int i = 0; i < N * N; i++)
			fwrite(px + 4 * i, 1, 3, f);
		fclose(f);
	}
	return triangle ? !(other > 15000 && !untouched) : background != N * N;
}
