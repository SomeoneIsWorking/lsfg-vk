# lsfg-vk-integration

Reusable async integration library for LSFG-VK. This handles all Vulkan
presentation details so applications can add frame generation with minimal
code.

## What it does

- Creates exportable source/destination images for the LSFG backend
- Creates and exports a timeline semaphore for synchronization
- Opens the LSFG context
- Runs a background thread that:
  - Acquires swapchain images
  - Presents generated frames + the original frame
  - Signals a fence when the frame is complete
- Provides a simple callback-based API

## Build

Enabled by default when building lsfg-vk:

```bash
cmake -B build
 cmake --build build --target lsfg-vk-integration
```

To disable:

```bash
cmake -B build -DLSFGVK_BUILD_INTEGRATION=OFF
```

## Quick Start

```cpp
#include <lsfg-vk-integration/presenter.hpp>
#include <lsfg-vk-backend/lsfgvk.hpp>

// 1. Create the LSFG backend instance
auto backend = lsfgvk::backend::Instance(
    /* device picker */, "path/to/Lossless.dll", true);

// 2. Configure the presenter
lsfgvk::AsyncPresenter::Config config{};
config.device = myVkDevice;
config.physicalDevice = myVkPhysicalDevice;
config.graphicsQueue = myGraphicsQueue;
config.presentQueue = myPresentQueue; // may be same as graphicsQueue
config.queueFamilyIndex = myQueueFamily;
config.getDeviceProcAddr = vkGetDeviceProcAddr;
config.swapchain = mySwapchain;
config.swapchainImages = mySwapchainImages;
config.extent = myExtent;
config.multiplier = 2; // 2x frame generation

// 3. Create the presenter
auto presenter = std::make_unique<lsfgvk::AsyncPresenter>(backend, config);

// 4. Set the frame-return callback
presenter->setFrameReturnCallback([](void* userData) {
    auto* frame = static_cast<MyFrame*>(userData);
    // Return frame to pool for reuse
    myFramePool.push(frame);
});

// 5. Each frame, submit to LSFG instead of presenting normally
void onFrameRendered(MyFrame* frame) {
    lsfgvk::AsyncPresenter::Frame lsfgFrame{};
    lsfgFrame.image = frame->vkImage;
    lsfgFrame.width = frame->width;
    lsfgFrame.height = frame->height;
    lsfgFrame.renderReady = frame->renderReadySemaphore;
    lsfgFrame.presentDone = frame->presentDoneFence;
    lsfgFrame.userData = frame;

    presenter->submitFrame(lsfgFrame);
    // Continue immediately — LSFG handles presentation in the background
}
```

## Swapchain Requirements

LSFG needs extra swapchain images and FIFO present mode:

```cpp
uint32_t baseImageCount = 3; // your normal triple buffering
uint32_t multiplier = 2;

VkSwapchainCreateInfoKHR ci{};
ci.minImageCount = lsfgvk::requiredSwapchainImageCount(baseImageCount, multiplier);
ci.presentMode = lsfgvk::requiredPresentMode(); // VK_PRESENT_MODE_FIFO_KHR
ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
```

## API

### `lsfgvk::requiredSwapchainImageCount(baseImageCount, multiplier)`

Returns the minimum `minImageCount` required for the swapchain.

### `lsfgvk::requiredPresentMode()`

Returns `VK_PRESENT_MODE_FIFO_KHR`. LSFG requires FIFO because Mailbox and
Immediate drop generated frames.

### `lsfgvk::AsyncPresenter`

#### Constructor

```cpp
AsyncPresenter(backend::Instance& backend, const Config& config);
```

Initializes all Vulkan resources and starts the background thread.
Throws `std::exception` on failure.

#### `submitFrame(const Frame& frame)`

Non-blocking. Queues the frame for LSFG presentation. The application can
continue rendering immediately.

#### `setFrameReturnCallback(FrameReturnCallback callback)`

Called on the background thread when a frame has finished being presented.
The application should return the frame to its pool.

#### `shutdown()`

Signals the background thread to stop. The destructor waits for it to finish.

## Frame Struct

```cpp
struct Frame {
    VkImage image;           // Application's rendered image
    uint32_t width;          // Width of the rendered image
    uint32_t height;         // Height of the rendered image
    VkSemaphore renderReady; // Signaled when rendering is complete
    VkFence presentDone;     // Signaled when LSFG is done presenting
    void* userData;          // Returned in the callback
};
```

## Threading Model

- `submitFrame` is thread-safe and non-blocking.
- The background thread handles all `vkAcquireNextImageKHR`, blits, submits,
  and `vkQueuePresentKHR` calls.
- The frame-return callback is invoked on the background thread.
- The application should wait on `presentDone` (or use the callback) before
  reusing frame resources.

## Dependencies

- `lsfg-vk-backend` — the LSFG backend library
- Vulkan headers and a Vulkan loader
- C++20

## License

GPL-3.0-or-later (same as lsfg-vk)
