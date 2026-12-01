/* Minimal Vulkan depth/geometry bring-up. No GL emulation or commercial assets.
 */
#include "gpu.h"
#include "scene_shaders.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#ifdef __PS4__
void scene_ps4_image_ready(unsigned index);
#endif
#define W 1280
#define H 720
#define VK(call)                                                               \
  do {                                                                         \
    VkResult vk_status_ = (call);                                              \
    if (vk_status_ != VK_SUCCESS) {                                            \
      fprintf(stderr, "%s: %d\n", #call, vk_status_);                          \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)
typedef struct {
  VkImage image;
  VkImageView view;
  VkDeviceMemory memory;
  VkDescriptorSet set;
  VkDescriptorPool pool_owner;
  unsigned width,height;
  int dirty,uploaded;
} GpuTexture;
struct SceneGpu {
  VkInstance instance;
  VkPhysicalDevice physical;
  VkDevice device;
  VkQueue queue;
  VkSwapchainKHR swap;
  VkImage images[8], depth;
  VkImageView views[8], depth_view;
  VkFramebuffer targets[8];
  uint32_t count;
  VkDeviceMemory color_memory, depth_memory;
  VkRenderPass pass, clear_pass;
  VkPipelineLayout layout;
  VkPipeline pipelines[7], background_pipeline;
  VkBuffer buffer;
  VkDeviceMemory memory;
  void *mapped;
  size_t capacity;
  VkCommandPool pool;
  VkCommandBuffer command;
  VkFence fence;
  VkBuffer readback;
  VkDeviceMemory readback_memory;
  GpuTexture *textures;
  size_t texture_count;
  VkSampler sampler, actor_sampler;
  VkDescriptorSetLayout sets;
};
static uint32_t memory_type(SceneGpu *g, uint32_t mask,
                            VkMemoryPropertyFlags wanted) {
  VkPhysicalDeviceMemoryProperties p;
  vkGetPhysicalDeviceMemoryProperties(g->physical, &p);
  for (uint32_t i = 0; i < p.memoryTypeCount; ++i)
    if ((mask & (1u << i)) &&
        (p.memoryTypes[i].propertyFlags & wanted) == wanted)
      return i;
  fprintf(stderr, "No compatible Vulkan memory type\n");
  exit(1);
}
static VkDeviceMemory allocate(SceneGpu *g, VkMemoryRequirements r,
                               VkMemoryPropertyFlags flags) {
  VkMemoryAllocateInfo a = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                            .allocationSize = r.size,
                            .memoryTypeIndex =
                                memory_type(g, r.memoryTypeBits, flags)};
  VkDeviceMemory m;
  VK(vkAllocateMemory(g->device, &a, NULL, &m));
  return m;
}
static VkImage image(SceneGpu *g, VkFormat format, VkImageUsageFlags usage,
                     VkImageTiling tiling, VkMemoryPropertyFlags flags,
                     VkDeviceMemory *memory) {
  VkImageCreateInfo i = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                         .imageType = VK_IMAGE_TYPE_2D,
                         .format = format,
                         .extent = {W, H, 1},
                         .mipLevels = 1,
                         .arrayLayers = 1,
                         .samples = VK_SAMPLE_COUNT_1_BIT,
                         .tiling = tiling,
                         .usage = usage};
  VkImage im;
  VK(vkCreateImage(g->device, &i, NULL, &im));
  VkMemoryRequirements r;
  vkGetImageMemoryRequirements(g->device, im, &r);
  *memory = allocate(g, r, flags);
  VK(vkBindImageMemory(g->device, im, *memory, 0));
  return im;
}
static VkImageView view(SceneGpu *g, VkImage image, VkFormat format,
                        VkImageAspectFlags aspect) {
  VkImageViewCreateInfo v = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                             .image = image,
                             .viewType = VK_IMAGE_VIEW_TYPE_2D,
                             .format = format,
                             .subresourceRange = {aspect, 0, 1, 0, 1}};
  VkImageView result;
  VK(vkCreateImageView(g->device, &v, NULL, &result));
  return result;
}
static void create_samplers(SceneGpu *g) {
  VkDescriptorSetLayoutBinding binding = {
      0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
      VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
  VkDescriptorSetLayoutCreateInfo sl = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = 1,
      .pBindings = &binding};
  VK(vkCreateDescriptorSetLayout(g->device, &sl, NULL, &g->sets));
  VkSamplerCreateInfo sampler = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                 .magFilter = VK_FILTER_LINEAR,
                                 .minFilter = VK_FILTER_LINEAR,
                                 .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                 .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                 .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                 .addressModeW =
                                     VK_SAMPLER_ADDRESS_MODE_REPEAT};
  VK(vkCreateSampler(g->device, &sampler, NULL, &g->sampler));
  sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
  sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  VK(vkCreateSampler(g->device, &sampler, NULL, &g->actor_sampler));
}

static void write_pixels(SceneGpu *g,GpuTexture *t,const unsigned char *rgba) {
  VkMemoryRequirements allocation;
  vkGetImageMemoryRequirements(g->device,t->image,&allocation);
  VkImageSubresource sub = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
  VkSubresourceLayout layout;
  vkGetImageSubresourceLayout(g->device, t->image, &sub, &layout);
  if (layout.rowPitch < t->width * 4 ||
      layout.offset + layout.rowPitch * t->height > allocation.size)
    exit(1);
  void *mapped;
  VK(vkMapMemory(g->device, t->memory, 0, VK_WHOLE_SIZE, 0, &mapped));
  for (unsigned y = 0; y < t->height; ++y)
    memcpy((char *)mapped + layout.offset + y * layout.rowPitch,
           rgba + (size_t)y * t->width * 4, t->width * 4);
  VkMappedMemoryRange range = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                               .memory = t->memory,
                               .size = VK_WHOLE_SIZE};
  VK(vkFlushMappedMemoryRanges(g->device, 1, &range));
  vkUnmapMemory(g->device, t->memory);
}

int scene_gpu_update_texture(SceneGpu *g,unsigned material,const unsigned char *rgba) {
  if (!g || material>=g->texture_count || !g->textures[material].image || !rgba) return -1;
  write_pixels(g,g->textures+material,rgba);
  g->textures[material].dirty=1;
  return 0;
}
int scene_gpu_add_textures(SceneGpu *g,const SceneTexture *textures,size_t count,unsigned *first) {
  if (!g || !textures || !count || !first) return -1;
  /* Keep material indices stable for live batches. Reuse the first contiguous
   * range released by an inactive room, extending a free tail if necessary. */
  size_t start=0,available=0;
  for (size_t i=0;i<g->texture_count && available<count;++i) {
    if (g->textures[i].image) {start=i+1;available=0;}
    else ++available;
  }
  if (count>UINT32_MAX-start || start+count>SIZE_MAX/sizeof(GpuTexture)) return -1;
  size_t end=start+count;
  if (end>g->texture_count) {
    GpuTexture *all=realloc(g->textures,end*sizeof *all);
    if (!all) return -1;
    memset(all+g->texture_count,0,(end-g->texture_count)*sizeof *all);
    g->textures=all;
    g->texture_count=end;
  }
  VkDescriptorPool pool_handle;
  VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                               (uint32_t)count};
  VkDescriptorPoolCreateInfo pool = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = (uint32_t)count,
      .poolSizeCount = 1,
      .pPoolSizes = &size};
  VK(vkCreateDescriptorPool(g->device, &pool, NULL, &pool_handle));
  for (size_t i = 0; i < count; ++i) {
    GpuTexture *t = g->textures+start+i;
    const SceneTexture *in = textures + i;
    if (!in->rgba || !in->width || !in->height || in->width > 4096 ||
        in->height > 4096)
      exit(1);
    VkImageCreateInfo im = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                            .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8G8B8A8_SRGB,
                            .extent = {in->width, in->height, 1},
                            .mipLevels = 1,
                            .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_LINEAR,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
                            .initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED};
    VK(vkCreateImage(g->device, &im, NULL, &t->image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(g->device, t->image, &req);
    t->memory = allocate(g, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    VK(vkBindImageMemory(g->device, t->image, t->memory, 0));
    t->width=in->width;
    t->height=in->height;
    write_pixels(g,t,in->rgba);
    t->view = view(g, t->image, im.format, VK_IMAGE_ASPECT_COLOR_BIT);
    VkDescriptorSetAllocateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool_handle,
        .descriptorSetCount = 1,
        .pSetLayouts = &g->sets};
    VK(vkAllocateDescriptorSets(g->device, &ds, &t->set));
    VkDescriptorImageInfo info = {in->linear_clamp ? g->actor_sampler
                                                   : g->sampler,
                                  t->view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = t->set,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &info};
    vkUpdateDescriptorSets(g->device, 1, &write, 0, NULL);
  }
  g->textures[start].pool_owner=pool_handle;
  *first=(unsigned)start;
  return 0;
}
/* Called between completed frame submissions, once per allocation group. */
int scene_gpu_release_textures(SceneGpu *g,unsigned first,size_t count) {
  if (!g || !count || first>=g->texture_count || count>g->texture_count-first ||
      !g->textures[first].pool_owner) return -1;
  size_t end=first+count;
  for (size_t i=first+1;i<end;++i)
    if (g->textures[i].pool_owner || !g->textures[i].image) return -1;
  if (end<g->texture_count && g->textures[end].image && !g->textures[end].pool_owner) return -1;
  vkDestroyDescriptorPool(g->device,g->textures[first].pool_owner,NULL);
  for (size_t i=first;i<end;++i) {
    GpuTexture *t=g->textures+i;
    vkDestroyImageView(g->device,t->view,NULL);
    vkDestroyImage(g->device,t->image,NULL);
    vkFreeMemory(g->device,t->memory,NULL);
    *t=(GpuTexture){0};
  }
  return 0;
}
static int reserve_vertices(SceneGpu *g,size_t vertices) {
  if (vertices<=g->capacity) return 0;
  if (vertices>10000000) return -1;
  /* Each submission completes before draw returns. Replacing this buffer
   * between frames cannot invalidate an in-flight batch. */
  if (g->buffer) {
    vkUnmapMemory(g->device,g->memory);
    vkDestroyBuffer(g->device,g->buffer,NULL);
    vkFreeMemory(g->device,g->memory,NULL);
  }
  VkBufferCreateInfo b = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                          .size = (vertices + 3) * sizeof(SceneVertex),
                          .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT};
  VK(vkCreateBuffer(g->device, &b, NULL, &g->buffer));
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(g->device, g->buffer, &req);
  g->memory = allocate(g, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
  VK(vkBindBufferMemory(g->device, g->buffer, g->memory, 0));
  VK(vkMapMemory(g->device, g->memory, 0, VK_WHOLE_SIZE, 0, &g->mapped));
  const SceneVertex background[] = {
      {.position={-1,-1,1,1}}, {.position={3,-1,1,1}}, {.position={-1,3,1,1}}};
  memcpy((SceneVertex *)g->mapped+vertices,background,sizeof background);
  g->capacity=vertices;
  return 0;
}
SceneGpu *scene_gpu_create(size_t vertices, const SceneTexture *textures,
                           size_t texture_count) {
  if (!vertices || vertices > 10000000 || !textures || !texture_count ||
      texture_count > 4096)
    return NULL;
  SceneGpu *g = calloc(1, sizeof *g);
  if (!g)
    return NULL;

  VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  VK(vkCreateInstance(&ci, NULL, &g->instance));
  uint32_t n = 1;
  VK(vkEnumeratePhysicalDevices(g->instance, &n, &g->physical));
  if (!n)
    exit(1);
  uint32_t queues = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &queues, NULL);
  VkQueueFamilyProperties *qp = calloc(queues, sizeof *qp);
  if (!qp)
    exit(1);
  vkGetPhysicalDeviceQueueFamilyProperties(g->physical, &queues, qp);
  uint32_t family = 0;
  while (family < queues && !(qp[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
    ++family;
  free(qp);
  if (family == queues)
    exit(1);
  float priority = 1;
  VkDeviceQueueCreateInfo q = {.sType =
                                   VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                               .queueFamilyIndex = family,
                               .queueCount = 1,
                               .pQueuePriorities = &priority};
  VkDeviceCreateInfo d = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                          .queueCreateInfoCount = 1,
                          .pQueueCreateInfos = &q};
#ifdef __PS4__
  const char *ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
  d.enabledExtensionCount = 1;
  d.ppEnabledExtensionNames = &ext;
#endif
  VK(vkCreateDevice(g->physical, &d, NULL, &g->device));
  vkGetDeviceQueue(g->device, family, 0, &g->queue);
  VkFormat color = VK_FORMAT_R8G8B8A8_SRGB;
#ifdef __PS4__
  color = VK_FORMAT_R8G8B8A8_SRGB;
  VkSwapchainCreateInfoKHR s = {
      .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
      .minImageCount = 4,
      .imageFormat = color,
      .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
      .imageExtent = {W, H},
      .imageArrayLayers = 1,
      .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
      .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
      .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      .presentMode = VK_PRESENT_MODE_FIFO_KHR};
  VK(vkCreateSwapchainKHR(g->device, &s, NULL, &g->swap));
  VK(vkGetSwapchainImagesKHR(g->device, g->swap, &g->count, NULL));
  if (g->count > 8)
    exit(1);
  VK(vkGetSwapchainImagesKHR(g->device, g->swap, &g->count, g->images));
  VkImageLayout final = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
#else
  g->count = 1;
  g->images[0] = image(g, color,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       VK_IMAGE_TILING_OPTIMAL,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &g->color_memory);
  VkBufferCreateInfo rb = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                           .size = W * H * 4,
                           .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
  VK(vkCreateBuffer(g->device, &rb, NULL, &g->readback));
  VkMemoryRequirements rr;
  vkGetBufferMemoryRequirements(g->device, g->readback, &rr);
  g->readback_memory = allocate(g, rr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
  VK(vkBindBufferMemory(g->device, g->readback, g->readback_memory, 0));
  VkImageLayout final = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
#endif
  g->depth = image(g, VK_FORMAT_D32_SFLOAT,
                   VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                   VK_IMAGE_TILING_OPTIMAL, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                   &g->depth_memory);
  g->depth_view =
      view(g, g->depth, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT);
  VkAttachmentDescription a[2] = {
      {.format = color,
       .samples = VK_SAMPLE_COUNT_1_BIT,
       .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
       .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
       .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
       .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
       .finalLayout = final},
      {.format = VK_FORMAT_D32_SFLOAT,
       .samples = VK_SAMPLE_COUNT_1_BIT,
       .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
       .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
       .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
       .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
       .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
  VkAttachmentReference cr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                        dr = {1,
                              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub = {.pipelineBindPoint =
                                  VK_PIPELINE_BIND_POINT_GRAPHICS,
                              .colorAttachmentCount = 1,
                              .pColorAttachments = &cr,
                              .pDepthStencilAttachment = &dr};
  VkSubpassDependency dep = {
      .srcSubpass = VK_SUBPASS_EXTERNAL,
      .dstSubpass = 0,
      .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
      .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
  VkRenderPassCreateInfo rp = {.sType =
                                   VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
                               .attachmentCount = 2,
                               .pAttachments = a,
                               .subpassCount = 1,
                               .pSubpasses = &sub,
                               .dependencyCount = 1,
                               .pDependencies = &dep};
  VK(vkCreateRenderPass(g->device, &rp, NULL, &g->clear_pass));
  /* Current OpenGNM ICD clears DB_RENDER_CONTROL only at EndRenderPass.
   * End the clear-only pass before any scene draw; LOAD preserves its depth. */
  a[0].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  a[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a[0].initialLayout = final;
  a[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  VK(vkCreateRenderPass(g->device, &rp, NULL, &g->pass));
  for (uint32_t i = 0; i < g->count; ++i) {
    g->views[i] = view(g, g->images[i], color, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageView attachments[] = {g->views[i], g->depth_view};
    VkFramebufferCreateInfo fb = {.sType =
                                      VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                                  .renderPass = g->pass,
                                  .attachmentCount = 2,
                                  .pAttachments = attachments,
                                  .width = W,
                                  .height = H,
                                  .layers = 1};
    VK(vkCreateFramebuffer(g->device, &fb, NULL, &g->targets[i]));
  }
  create_samplers(g);
  unsigned first;
  if (scene_gpu_add_textures(g,textures,texture_count,&first) || reserve_vertices(g,vertices)) {
    scene_gpu_destroy(g);
    return NULL;
  }
  VkPipelineLayoutCreateInfo pl = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = 1,
      .pSetLayouts = &g->sets};
  VK(vkCreatePipelineLayout(g->device, &pl, NULL, &g->layout));
  VkShaderModule modules[2];
  VkShaderModuleCreateInfo sm = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = sizeof scene_vert,
      .pCode = scene_vert};
  VK(vkCreateShaderModule(g->device, &sm, NULL, &modules[0]));
  sm.codeSize = sizeof scene_frag;
  sm.pCode = scene_frag;
  VK(vkCreateShaderModule(g->device, &sm, NULL, &modules[1]));
  VkPipelineShaderStageCreateInfo stages[2] = {
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
       .stage = VK_SHADER_STAGE_VERTEX_BIT,
       .module = modules[0],
       .pName = "main"},
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
       .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
       .module = modules[1],
       .pName = "main"}};
  VkVertexInputBindingDescription vb = {0, sizeof(SceneVertex),
                                        VK_VERTEX_INPUT_RATE_VERTEX};
  VkVertexInputAttributeDescription at[4] = {
      {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
      {1, 0, VK_FORMAT_R32G32_SFLOAT, 16},
      {2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(SceneVertex,color)},
      {3, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(SceneVertex,offset)}};
  VkPipelineVertexInputStateCreateInfo vi = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
      .vertexBindingDescriptionCount = 1,
      .pVertexBindingDescriptions = &vb,
      .vertexAttributeDescriptionCount = 4,
      .pVertexAttributeDescriptions = at};
  VkPipelineInputAssemblyStateCreateInfo ia = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
      .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
  VkViewport vp = {0, 0, W, H, 0, 1};
  VkRect2D sc = {{0, 0}, {W, H}};
  VkPipelineViewportStateCreateInfo vs = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
      .viewportCount = 1,
      .pViewports = &vp,
      .scissorCount = 1,
      .pScissors = &sc};
  VkPipelineRasterizationStateCreateInfo rs = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
      .polygonMode = VK_POLYGON_MODE_FILL,
      .cullMode = VK_CULL_MODE_NONE,
      .lineWidth = 1};
  VkPipelineMultisampleStateCreateInfo ms = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
  VkPipelineDepthStencilStateCreateInfo ds = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
      .depthTestEnable = VK_TRUE,
      .depthWriteEnable = VK_TRUE,
      .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL};
  VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 15};
  VkPipelineColorBlendStateCreateInfo cb = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
      .attachmentCount = 1,
      .pAttachments = &ba};
  VkGraphicsPipelineCreateInfo pi = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .stageCount = 2,
      .pStages = stages,
      .pVertexInputState = &vi,
      .pInputAssemblyState = &ia,
      .pViewportState = &vs,
      .pRasterizationState = &rs,
      .pMultisampleState = &ms,
      .pDepthStencilState = &ds,
      .pColorBlendState = &cb,
      .layout = g->layout,
      .renderPass = g->pass};
  /* 0: Opaque (Z-test ON, Z-write ON, blend OFF) */
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->pipelines[0]));
  /* 1: Alpha-blend (Z-test ON, Z-write OFF, SRC_ALPHA / ONE_MINUS_SRC_ALPHA) */
  ds.depthWriteEnable = VK_FALSE;
  ba.blendEnable = VK_TRUE;
  ba.colorBlendOp = VK_BLEND_OP_ADD;
  ba.alphaBlendOp = VK_BLEND_OP_ADD;
  ba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->pipelines[1]));
  /* 2: Additive (Z-test ON, Z-write OFF, ONE / ONE) */
  ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
  ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->pipelines[2]));
  /* 3: Multiplicative (Z-test ON, Z-write OFF, DST_COLOR / ZERO) */
  ba.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
  ba.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->pipelines[3]));
  /* 4: Overlay Opaque (Z-test OFF, Z-write OFF, blend OFF) */
  ds.depthTestEnable = VK_FALSE;
  ba.blendEnable = VK_FALSE;
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->pipelines[4]));
  /* 5: Overlay Alpha-blend (Z-test OFF, Z-write OFF, SRC_ALPHA / ONE_MINUS_SRC_ALPHA) */
  ba.blendEnable = VK_TRUE;
  ba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->pipelines[5]));
  /* 6: Overlay Additive (Z-test OFF, Z-write OFF, ONE / ONE) */
  ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
  ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->pipelines[6]));
  /* Background clear pass: writes black color + depth=1.0 to every pixel */
  ds.depthTestEnable = VK_TRUE;
  ds.depthWriteEnable = VK_TRUE;
  ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  ba.blendEnable = VK_FALSE;
  VkShaderModule background_frag_module;
  sm.codeSize = sizeof background_frag;
  sm.pCode = background_frag;
  VK(vkCreateShaderModule(g->device, &sm, NULL, &background_frag_module));
  stages[1].module = background_frag_module;
  VK(vkCreateGraphicsPipelines(g->device, VK_NULL_HANDLE, 1, &pi, NULL, &g->background_pipeline));
  vkDestroyShaderModule(g->device,background_frag_module,NULL);
  for (unsigned i = 0; i < 2; ++i)
    vkDestroyShaderModule(g->device, modules[i], NULL);
  VkCommandPoolCreateInfo cp = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = family};
  VK(vkCreateCommandPool(g->device, &cp, NULL, &g->pool));
  VkCommandBufferAllocateInfo ca = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = g->pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1};
  VK(vkAllocateCommandBuffers(g->device, &ca, &g->command));
  VkFenceCreateInfo f = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VK(vkCreateFence(g->device, &f, NULL, &g->fence));
  return g;
}
void scene_gpu_draw(SceneGpu *g, const SceneVertex *vertices, size_t count,
                    const SceneBatch *batches, size_t batch_count, size_t first_overlay) {
  if (reserve_vertices(g,count))
    exit(1);
  uint32_t index = 0;
#ifdef __PS4__
  VK(vkResetFences(g->device, 1, &g->fence));
  VK(vkAcquireNextImageKHR(g->device, g->swap, 2000000000ull, VK_NULL_HANDLE,
                           g->fence, &index));
  VK(vkWaitForFences(g->device, 1, &g->fence, VK_TRUE, 2000000000ull));
  if (index >= g->count)
    exit(1);
  scene_ps4_image_ready(index);
#endif
  memcpy(g->mapped, vertices, count * sizeof *vertices);
  VkMappedMemoryRange range = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                               .memory = g->memory,
                               .size = VK_WHOLE_SIZE};
  VK(vkFlushMappedMemoryRanges(g->device, 1, &range));
  VK(vkResetCommandBuffer(g->command, 0));
  VkCommandBufferBeginInfo begin = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  VK(vkBeginCommandBuffer(g->command, &begin));
  VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                        .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
                        .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT};
  vkCmdPipelineBarrier(g->command, VK_PIPELINE_STAGE_HOST_BIT,
                       VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1, &mb, 0, NULL,
                       0, NULL);
  for (size_t i=0;i<g->texture_count;++i) {
      if (!g->textures[i].image || (g->textures[i].uploaded && !g->textures[i].dirty)) continue;
      VkImageMemoryBarrier barrier = {
          .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
          .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
          .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
          .oldLayout = g->textures[i].uploaded?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_PREINITIALIZED,
          .newLayout = VK_IMAGE_LAYOUT_GENERAL,
          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
          .image = g->textures[i].image,
          .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
      vkCmdPipelineBarrier(g->command, VK_PIPELINE_STAGE_HOST_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0,
                           NULL, 1, &barrier);
      g->textures[i].uploaded=1;g->textures[i].dirty=0;
  }
  VkClearValue clear[2] = {{.color = {.float32 = {0.0f, 0.0f, 0.0f, 1.0f}}},
                           {.depthStencil = {1, 0}}};
  VkRenderPassBeginInfo rp = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                              .renderPass = g->clear_pass,
                              .framebuffer = g->targets[index],
                              .renderArea = {{0, 0}, {W, H}},
                              .clearValueCount = 2,
                              .pClearValues = clear};
  vkCmdBeginRenderPass(g->command, &rp, VK_SUBPASS_CONTENTS_INLINE);
  vkCmdEndRenderPass(g->command);
  rp.renderPass = g->pass;
  rp.clearValueCount = 0;
  rp.pClearValues = NULL;
  vkCmdBeginRenderPass(g->command, &rp, VK_SUBPASS_CONTENTS_INLINE);
  /* A moving-triangle capture exposed previous scanout colors despite a
   * successful attachment clear. Initialize every pixel with depth disabled. */
  VkDeviceSize background_offset=g->capacity*sizeof(SceneVertex);
  vkCmdBindPipeline(g->command,VK_PIPELINE_BIND_POINT_GRAPHICS,g->background_pipeline);
  vkCmdBindVertexBuffers(g->command,0,1,&g->buffer,&background_offset);
  vkCmdDraw(g->command,3,1,0,0);
  (void)first_overlay;
  VkDeviceSize offset = 0;
  VkPipeline current = VK_NULL_HANDLE;
  vkCmdBindVertexBuffers(g->command, 0, 1, &g->buffer, &offset);
  for (size_t i = 0; i < batch_count; ++i) {
    const SceneBatch *b = batches + i;
    if (!b->count) continue;
    unsigned pidx = (b->blend < 7u) ? b->blend : 0u;
    VkPipeline pipeline = g->pipelines[pidx];
    if (current != pipeline) {
      vkCmdBindPipeline(g->command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      current = pipeline;
    }
    if (b->texture >= g->texture_count || !g->textures[b->texture].set || b->first > count ||
        b->count > count - b->first)
      exit(1);
    vkCmdBindDescriptorSets(g->command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            g->layout, 0, 1, &g->textures[b->texture].set, 0,
                            NULL);
    VkDeviceSize batch_offset = (VkDeviceSize)b->first * sizeof(SceneVertex);
    vkCmdBindVertexBuffers(g->command, 0, 1, &g->buffer, &batch_offset);
    vkCmdDraw(g->command, b->count, 1, 0, 0);
  }
  vkCmdEndRenderPass(g->command);
#ifndef __PS4__
  VkMemoryBarrier ready = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                           .srcAccessMask =
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
  vkCmdPipelineBarrier(
      g->command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &ready, 0, NULL, 0, NULL);
  VkBufferImageCopy copy = {
      .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .imageExtent = {W, H, 1}};
  vkCmdCopyImageToBuffer(g->command, g->images[0],
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g->readback, 1,
                         &copy);
  VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                          .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                          .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
  vkCmdPipelineBarrier(g->command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0,
                       NULL);
#endif
  VK(vkEndCommandBuffer(g->command));
  VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                         .commandBufferCount = 1,
                         .pCommandBuffers = &g->command};
  VK(vkResetFences(g->device, 1, &g->fence));
  VK(vkQueueSubmit(g->queue, 1, &submit, g->fence));
  VK(vkWaitForFences(g->device, 1, &g->fence, VK_TRUE, 2000000000ull));
#ifdef __PS4__
  VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                              .swapchainCount = 1,
                              .pSwapchains = &g->swap,
                              .pImageIndices = &index};
  VK(vkQueuePresentKHR(g->queue, &present));
#endif
}
void scene_gpu_capture(SceneGpu *g, const char *path) {
#ifndef __PS4__
  void *p;
  VK(vkMapMemory(g->device, g->readback_memory, 0, VK_WHOLE_SIZE, 0, &p));
  VkMappedMemoryRange range = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                               .memory = g->readback_memory,
                               .size = VK_WHOLE_SIZE};
  VK(vkInvalidateMappedMemoryRanges(g->device, 1, &range));
  FILE *f = fopen(path, "wbx");
  if (!f)
    exit(1);
  fprintf(f, "P6\n%d %d\n255\n", W, H);
  for (unsigned y = 0; y < H; ++y)
    for (unsigned x = 0; x < W; ++x)
      if (fwrite((char *)p + (y * W + x) * 4, 1, 3, f) != 3)
        exit(1);
  if (fclose(f))
    exit(1);
  vkUnmapMemory(g->device, g->readback_memory);
#else
  (void)g;
  (void)path;
#endif
}
void scene_gpu_destroy(SceneGpu *g) {
  if (!g)
    return;
  VK(vkDeviceWaitIdle(g->device));
  vkDestroyFence(g->device, g->fence, NULL);
  vkDestroyCommandPool(g->device, g->pool, NULL);
  for (size_t i=0;i<g->texture_count;++i)
    if (g->textures[i].pool_owner) vkDestroyDescriptorPool(g->device,g->textures[i].pool_owner,NULL);
  for (size_t i = 0; i < g->texture_count; ++i) {
    vkDestroyImageView(g->device, g->textures[i].view, NULL);
    vkDestroyImage(g->device, g->textures[i].image, NULL);
    vkFreeMemory(g->device, g->textures[i].memory, NULL);
  }
  free(g->textures);
  vkDestroySampler(g->device, g->sampler, NULL);
  vkDestroySampler(g->device, g->actor_sampler, NULL);
  for (unsigned i = 0; i < 7; ++i) vkDestroyPipeline(g->device, g->pipelines[i], NULL);
  vkDestroyPipeline(g->device, g->background_pipeline, NULL);
  vkDestroyPipelineLayout(g->device, g->layout, NULL);
  vkDestroyDescriptorSetLayout(g->device, g->sets, NULL);
  if (g->mapped) vkUnmapMemory(g->device, g->memory);
  vkDestroyBuffer(g->device, g->buffer, NULL);
  vkFreeMemory(g->device, g->memory, NULL);
  for (uint32_t i = 0; i < g->count; ++i) {
    vkDestroyFramebuffer(g->device, g->targets[i], NULL);
    vkDestroyImageView(g->device, g->views[i], NULL);
  }
  vkDestroyRenderPass(g->device, g->pass, NULL);
  vkDestroyRenderPass(g->device, g->clear_pass, NULL);
  vkDestroyImageView(g->device, g->depth_view, NULL);
  vkDestroyImage(g->device, g->depth, NULL);
  vkFreeMemory(g->device, g->depth_memory, NULL);
#ifdef __PS4__
  vkDestroySwapchainKHR(g->device, g->swap, NULL);
#else
  vkDestroyBuffer(g->device, g->readback, NULL);
  vkFreeMemory(g->device, g->readback_memory, NULL);
  vkDestroyImage(g->device, g->images[0], NULL);
  vkFreeMemory(g->device, g->color_memory, NULL);
#endif
  vkDestroyDevice(g->device, NULL);
  vkDestroyInstance(g->instance, NULL);
  free(g);
}
