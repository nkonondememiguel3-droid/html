/* Unit tests for the Vulkan configuration choices (no GPU needed). */
#include "ut.h"
#include "vk_choose.h"

#define N(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

static VkSurfaceFormatKHR fmt(VkFormat f) {
  VkSurfaceFormatKHR s = {f, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
  return s;
}

UT_TEST(format_prefers_bgra_unorm) {
  VkSurfaceFormatKHR f[] = {fmt(VK_FORMAT_R8G8B8A8_SRGB),
                            fmt(VK_FORMAT_R8G8B8A8_UNORM),
                            fmt(VK_FORMAT_B8G8R8A8_UNORM)};
  UT_ASSERT_EQ_INT(VK_FORMAT_B8G8R8A8_UNORM,
                   vkc_choose_surface_format(f, N(f)).format);
}

UT_TEST(format_falls_back_to_rgba_unorm_then_first) {
  VkSurfaceFormatKHR a[] = {fmt(VK_FORMAT_A2B10G10R10_UNORM_PACK32),
                            fmt(VK_FORMAT_R8G8B8A8_UNORM)};
  VkSurfaceFormatKHR b[] = {fmt(VK_FORMAT_A2B10G10R10_UNORM_PACK32)};
  UT_ASSERT_EQ_INT(VK_FORMAT_R8G8B8A8_UNORM,
                   vkc_choose_surface_format(a, N(a)).format);
  UT_ASSERT_EQ_INT(VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                   vkc_choose_surface_format(b, N(b)).format);
}

UT_TEST(format_ignores_wrong_colour_space) {
  VkSurfaceFormatKHR f[] = {
      {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT},
      fmt(VK_FORMAT_R8G8B8A8_UNORM)};
  UT_ASSERT_EQ_INT(VK_FORMAT_R8G8B8A8_UNORM,
                   vkc_choose_surface_format(f, N(f)).format);
}

UT_TEST(format_undefined_means_anything) {
  VkSurfaceFormatKHR f[] = {fmt(VK_FORMAT_UNDEFINED)};
  VkSurfaceFormatKHR got = vkc_choose_surface_format(f, N(f));
  UT_ASSERT_EQ_INT(VK_FORMAT_B8G8R8A8_UNORM, got.format);
  UT_ASSERT_EQ_INT(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, got.colorSpace);
}

UT_TEST(present_mode_vsync_is_fifo) {
  VkPresentModeKHR m[] = {VK_PRESENT_MODE_MAILBOX_KHR,
                          VK_PRESENT_MODE_IMMEDIATE_KHR,
                          VK_PRESENT_MODE_FIFO_KHR};
  UT_ASSERT_EQ_INT(VK_PRESENT_MODE_FIFO_KHR,
                   vkc_choose_present_mode(m, N(m), 1));
}

UT_TEST(present_mode_without_vsync_prefers_mailbox) {
  VkPresentModeKHR all[] = {VK_PRESENT_MODE_FIFO_KHR,
                            VK_PRESENT_MODE_IMMEDIATE_KHR,
                            VK_PRESENT_MODE_MAILBOX_KHR};
  VkPresentModeKHR no_mailbox[] = {VK_PRESENT_MODE_FIFO_KHR,
                                   VK_PRESENT_MODE_IMMEDIATE_KHR};
  VkPresentModeKHR fifo_only[] = {VK_PRESENT_MODE_FIFO_KHR};
  UT_ASSERT_EQ_INT(VK_PRESENT_MODE_MAILBOX_KHR,
                   vkc_choose_present_mode(all, N(all), 0));
  UT_ASSERT_EQ_INT(VK_PRESENT_MODE_IMMEDIATE_KHR,
                   vkc_choose_present_mode(no_mailbox, N(no_mailbox), 0));
  UT_ASSERT_EQ_INT(VK_PRESENT_MODE_FIFO_KHR,
                   vkc_choose_present_mode(fifo_only, N(fifo_only), 0));
}

static VkSurfaceCapabilitiesKHR caps(uint32_t cur_w, uint32_t cur_h) {
  VkSurfaceCapabilitiesKHR c = {0};
  c.currentExtent.width = cur_w;
  c.currentExtent.height = cur_h;
  c.minImageExtent.width = c.minImageExtent.height = 1;
  c.maxImageExtent.width = c.maxImageExtent.height = 4096;
  c.minImageCount = 2;
  c.maxImageCount = 8;
  return c;
}

UT_TEST(extent_uses_current_extent_when_fixed) {
  VkSurfaceCapabilitiesKHR c = caps(800, 600);
  VkExtent2D e = vkc_choose_extent(&c, 1234, 999);
  UT_ASSERT_EQ_UINT(800, e.width);
  UT_ASSERT_EQ_UINT(600, e.height);
}

UT_TEST(extent_clamps_window_size_when_free) {
  VkSurfaceCapabilitiesKHR c = caps(UINT32_MAX, UINT32_MAX);
  VkExtent2D e = vkc_choose_extent(&c, 640, 480);
  UT_ASSERT_EQ_UINT(640, e.width);
  UT_ASSERT_EQ_UINT(480, e.height);
  e = vkc_choose_extent(&c, 10000, 0);
  UT_ASSERT_EQ_UINT(4096, e.width);
  UT_ASSERT_EQ_UINT(1, e.height);
}

UT_TEST(image_count_is_min_plus_one_capped) {
  VkSurfaceCapabilitiesKHR c = caps(1, 1);
  UT_ASSERT_EQ_UINT(3, vkc_choose_image_count(&c));
  c.maxImageCount = 2;
  UT_ASSERT_EQ_UINT(2, vkc_choose_image_count(&c));
  c.maxImageCount = 0; /* unlimited */
  c.minImageCount = 5;
  UT_ASSERT_EQ_UINT(6, vkc_choose_image_count(&c));
}

static VkQueueFamilyProperties family(VkQueueFlags flags) {
  VkQueueFamilyProperties p = {0};
  p.queueFlags = flags;
  p.queueCount = 1;
  return p;
}

UT_TEST(queue_prefers_one_family_for_graphics_and_present) {
  VkQueueFamilyProperties f[] = {family(VK_QUEUE_GRAPHICS_BIT),
                                 family(VK_QUEUE_COMPUTE_BIT),
                                 family(VK_QUEUE_GRAPHICS_BIT)};
  VkBool32 present[] = {VK_FALSE, VK_TRUE, VK_TRUE};
  uint32_t pf = 99;
  UT_ASSERT_EQ_UINT(2, vkc_choose_queue_family(f, present, N(f), &pf));
  UT_ASSERT_EQ_UINT(2, pf);
}

UT_TEST(queue_accepts_separate_present_family) {
  VkQueueFamilyProperties f[] = {family(VK_QUEUE_GRAPHICS_BIT),
                                 family(VK_QUEUE_TRANSFER_BIT)};
  VkBool32 present[] = {VK_FALSE, VK_TRUE};
  uint32_t pf = 99;
  UT_ASSERT_EQ_UINT(0, vkc_choose_queue_family(f, present, N(f), &pf));
  UT_ASSERT_EQ_UINT(1, pf);
}

UT_TEST(queue_none_without_graphics_or_present) {
  VkQueueFamilyProperties f[] = {family(VK_QUEUE_COMPUTE_BIT)};
  VkBool32 present[] = {VK_TRUE};
  VkQueueFamilyProperties g[] = {family(VK_QUEUE_GRAPHICS_BIT)};
  VkBool32 nopresent[] = {VK_FALSE};
  uint32_t pf;
  UT_ASSERT_EQ_UINT(VKC_NO_QUEUE, vkc_choose_queue_family(f, present, 1, &pf));
  UT_ASSERT_EQ_UINT(VKC_NO_QUEUE,
                    vkc_choose_queue_family(g, nopresent, 1, &pf));
}

static vkc_device_info good_device(VkPhysicalDeviceType type) {
  vkc_device_info d = {VK_API_VERSION_1_3, type, 1, 1, 1, 1};
  return d;
}

UT_TEST(device_score_prefers_discrete) {
  vkc_device_info disc = good_device(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  vkc_device_info integ = good_device(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  vkc_device_info cpu = good_device(VK_PHYSICAL_DEVICE_TYPE_CPU);
  UT_ASSERT(vkc_score_device(&disc) > vkc_score_device(&integ));
  UT_ASSERT(vkc_score_device(&integ) > vkc_score_device(&cpu));
  UT_ASSERT(vkc_score_device(&cpu) > 0);
}

UT_TEST(device_score_rejects_missing_requirements) {
  vkc_device_info d = good_device(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  d.api_version = VK_API_VERSION_1_2;
  UT_ASSERT_EQ_INT(0, vkc_score_device(&d));
  d = good_device(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  d.has_swapchain_ext = 0;
  UT_ASSERT_EQ_INT(0, vkc_score_device(&d));
  d = good_device(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  d.dynamic_rendering = 0;
  UT_ASSERT_EQ_INT(0, vkc_score_device(&d));
  d = good_device(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  d.synchronization2 = 0;
  UT_ASSERT_EQ_INT(0, vkc_score_device(&d));
  d = good_device(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
  d.has_queue = 0;
  UT_ASSERT_EQ_INT(0, vkc_score_device(&d));
}

int main(void) {
  static const ut_case cases[] = {
      UT_CASE(format_prefers_bgra_unorm),
      UT_CASE(format_falls_back_to_rgba_unorm_then_first),
      UT_CASE(format_ignores_wrong_colour_space),
      UT_CASE(format_undefined_means_anything),
      UT_CASE(present_mode_vsync_is_fifo),
      UT_CASE(present_mode_without_vsync_prefers_mailbox),
      UT_CASE(extent_uses_current_extent_when_fixed),
      UT_CASE(extent_clamps_window_size_when_free),
      UT_CASE(image_count_is_min_plus_one_capped),
      UT_CASE(queue_prefers_one_family_for_graphics_and_present),
      UT_CASE(queue_accepts_separate_present_family),
      UT_CASE(queue_none_without_graphics_or_present),
      UT_CASE(device_score_prefers_discrete),
      UT_CASE(device_score_rejects_missing_requirements),
  };
  return ut_run("vk_choose", cases, UT_COUNT(cases));
}
