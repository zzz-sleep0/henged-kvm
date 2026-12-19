// SPDX-License-Identifier: GPL-2.0-only
/* A regular headless Vulkan program, no Hosted or KGSL calls. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { \
	fprintf(stderr, "%s returned %d at %d\n", #call, r_, __LINE__); return 1; \
} } while (0)
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "failed: %s at %d\n", #cond, __LINE__); return 1; } } while (0)
enum { N = 65536 };
static uint32_t code[16384];

static uint32_t reference(uint32_t value, uint32_t i, uint32_t seed)
{
	uint32_t x = value ^ seed;
	for (unsigned j = 0; j < 32; j++)
		x = (x * 1664525u + 1013904223u) ^ ((i + j) * 2654435761u);
	return x;
}

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	CHECK(argc == 3);
	FILE *fp = fopen(argv[1], "rb");
	CHECK(fp);
	size_t size = fread(code, 1, sizeof(code), fp);
	CHECK(size && size % 4 == 0 && size < sizeof(code) && feof(fp));
	fclose(fp);
	uint32_t seed = strtoul(argv[2], NULL, 0);
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "hosted-vector", .apiVersion = VK_API_VERSION_1_1 };
	VkInstanceCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkInstance instance;
	VK(vkCreateInstance(&ii, NULL, &instance));
	uint32_t count = 1;
	VkPhysicalDevice physical;
	VK(vkEnumeratePhysicalDevices(instance, &count, &physical));
	CHECK(count == 1);
	VkPhysicalDeviceProperties prop;
	vkGetPhysicalDeviceProperties(physical, &prop);
	printf("Vulkan: %s vendor=%04x type=%d\n", prop.deviceName, prop.vendorID, prop.deviceType);
	CHECK(prop.vendorID == 0x5143 && prop.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
	VkQueueFamilyProperties families[16];
	count = 16;
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families);
	uint32_t q = 0;
	while (q < count && !(families[q].queueFlags & VK_QUEUE_COMPUTE_BIT)) q++;
	CHECK(q < count);
	float priority = 0.5f;
	VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = q, .queueCount = 1, .pQueuePriorities = &priority };
	VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1, .pQueueCreateInfos = &qi };
	VkDevice dev;
	VK(vkCreateDevice(physical, &di, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue(dev, q, 0, &queue);
	VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = N * 4,
		.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
	VkBuffer buf;
	VK(vkCreateBuffer(dev, &bi, NULL, &buf));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(dev, buf, &req);
	VkPhysicalDeviceMemoryProperties mem;
	vkGetPhysicalDeviceMemoryProperties(physical, &mem);
	uint32_t t = 0, need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	while (t < mem.memoryTypeCount && (!(req.memoryTypeBits & (1u << t)) ||
	       (mem.memoryTypes[t].propertyFlags & need) != need)) t++;
	CHECK(t < mem.memoryTypeCount);
	VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.memoryTypeIndex = t, .allocationSize = req.size };
	VkDeviceMemory memory;
	VK(vkAllocateMemory(dev, &ai, NULL, &memory));
	VK(vkBindBufferMemory(dev, buf, memory, 0));
	void *ptr;
	VK(vkMapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, &ptr));
	uint32_t *values = ptr;
	VkDescriptorSetLayoutBinding binding = { .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		.descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
	VkDescriptorSetLayoutCreateInfo li = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = 1, .pBindings = &binding };
	VkDescriptorSetLayout layout;
	VK(vkCreateDescriptorSetLayout(dev, &li, NULL, &layout));
	VkDescriptorPoolSize poolsize = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
	VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &poolsize };
	VkDescriptorPool pool;
	VK(vkCreateDescriptorPool(dev, &pi, NULL, &pool));
	VkDescriptorSetAllocateInfo si = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &layout };
	VkDescriptorSet set;
	VK(vkAllocateDescriptorSets(dev, &si, &set));
	VkDescriptorBufferInfo db = { buf, 0, N * 4 };
	VkWriteDescriptorSet write = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set,
		.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &db };
	vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
	VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
	VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 1, .pSetLayouts = &layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &range };
	VkPipelineLayout pl;
	VK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
	VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code };
	VkShaderModule shader;
	VK(vkCreateShaderModule(dev, &smi, NULL, &shader));
	VkComputePipelineCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.layout = pl, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		.stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader, .pName = "main" } };
	VkPipeline pipe;
	VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe));
	VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.queueFamilyIndex = q, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
	VkCommandPool cp;
	VK(vkCreateCommandPool(dev, &cpi, NULL, &cp));
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = cp, .commandBufferCount = 1, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY };
	VkCommandBuffer cb;
	VK(vkAllocateCommandBuffers(dev, &cai, &cb));
	VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence;
	VK(vkCreateFence(dev, &fi, NULL, &fence));
	for (uint32_t pass = 0; pass < 4; pass++, seed += 7919u) {
		for (uint32_t i = 0; i < N; i++)
			values[i] = i * 73u + pass;
		VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		VK(vkBeginCommandBuffer(cb, &begin));
		vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
		vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
		vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &seed);
		vkCmdDispatch(cb, N / 64, 1, 1);
		VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
			.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
		vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
			0, 1, &barrier, 0, NULL, 0, NULL);
		VK(vkEndCommandBuffer(cb));
		VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
		VK(vkQueueSubmit(queue, 1, &submit, fence));
		VK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull));
		VK(vkResetFences(dev, 1, &fence));
		uint64_t sum = 0;
		for (uint32_t i = 0; i < N; i++) {
			uint32_t expected = reference(i * 73u + pass, i, seed);
			if (values[i] != expected) {
				fprintf(stderr, "mismatch i=%u got=%08x expected=%08x\n", i, values[i], expected);
				return 1;
			}
			sum += values[i];
		}
		printf("pass %u seed=%u words=%u sum=%llu\n", pass, seed, N, (unsigned long long)sum);
	}
	VK(vkDeviceWaitIdle(dev));
	vkDestroyFence(dev, fence, NULL);
	vkDestroyCommandPool(dev, cp, NULL);
	vkDestroyPipeline(dev, pipe, NULL);
	vkDestroyShaderModule(dev, shader, NULL);
	vkDestroyPipelineLayout(dev, pl, NULL);
	vkDestroyDescriptorPool(dev, pool, NULL);
	vkDestroyDescriptorSetLayout(dev, layout, NULL);
	vkUnmapMemory(dev, memory);
	vkDestroyBuffer(dev, buf, NULL);
	vkFreeMemory(dev, memory, NULL);
	vkDestroyDevice(dev, NULL);
	vkDestroyInstance(instance, NULL);
	puts("VULKAN-COMPUTE-PASS");
}
