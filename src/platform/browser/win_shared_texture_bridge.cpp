#include "platform/browser/shared_texture_bridge.h"
#include "platform/win_utf8.h"

#include <spdlog/spdlog.h>

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <string_view>
#include <unordered_map>

namespace castor::platform::browser {

namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kSurfaceCount = 2;

/// A keyed mutex hands a slot over in whole steps: the writer holds key k, releases k + 1 for the
/// reader, and the reader releases k + 2. Keys only grow, so a key of a replaced frame is never
/// handed out twice.

/// Occurrences of a repeating condition between two log lines, so a per-frame fault cannot flood
/// the log while its first occurrence and its persistence still stay visible.
constexpr std::uint32_t kLogStride = 300;

std::size_t surfaceIndex(PaintSurface surface) noexcept
{
    return surface == PaintSurface::Popup ? 1u : 0u;
}

std::string hexResult(std::string_view what, HRESULT hr)
{
    char text[128] = {};
    std::snprintf(text,
                  sizeof(text),
                  "%.*s failed (HRESULT 0x%08lX)",
                  static_cast<int>(what.size()),
                  what.data(),
                  static_cast<unsigned long>(hr));
    return text;
}

/// Owns a Win32 kernel handle.
class KernelHandle {
public:
    KernelHandle() = default;
    explicit KernelHandle(HANDLE handle) : m_handle(handle) {}
    ~KernelHandle() { reset(); }
    KernelHandle(const KernelHandle &) = delete;
    KernelHandle &operator=(const KernelHandle &) = delete;

    HANDLE get() const noexcept { return m_handle; }
    bool valid() const noexcept { return m_handle != nullptr && m_handle != INVALID_HANDLE_VALUE; }

    void reset(HANDLE handle = nullptr)
    {
        if (valid()) {
            ::CloseHandle(m_handle);
        }
        m_handle = handle;
    }

private:
    HANDLE m_handle = nullptr;
};

/// One texture of a surface ring together with the mutex that serializes writer and reader.
struct Slot {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<IDXGIKeyedMutex> mutex;
    KernelHandle localHandle;
    /// Same handle, duplicated into the owner process; equals localHandle when there is none.
    std::uint64_t ownerHandle = 0;
    /// Key the writer acquires to take the slot back from the reader. It is 0 before the first
    /// frame, and one above the key of the last published frame afterwards.
    std::uint64_t acquireKey = 0;

    void release()
    {
        mutex.Reset();
        texture.Reset();
        localHandle.reset();
        ownerHandle = 0;
        // The mutex of a rebuilt slot starts over at key 0, so its keys start over too.
        acquireKey = 0;
    }
};

/// Ring of keyed-mutex textures handing frames of one paint surface to the consumer.
struct SurfaceRing {
    std::array<Slot, kSurfaceRingSize> slots;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t format = 0;
    std::uint32_t nextSlot = 0;
    bool allocated = false;

    void releaseTextures()
    {
        for (Slot &slot : slots) {
            slot.release();
        }
        width = 0;
        height = 0;
        format = 0;
        nextSlot = 0;
        allocated = false;
    }
};

struct TabTextures {
    std::array<SurfaceRing, kSurfaceCount> rings;
};

/// Worker-owned Direct3D 11 textures that receive engine frames through a device-local copy.
///
/// The engine hands out pooled textures whose handles die with the paint callback, so the worker
/// copies each frame into textures it owns. Those textures are shared with the consumer through
/// NT handles and a keyed mutex, which keeps pixels on the GPU for the whole path.
class D3d11SharedTextureBridge final : public SharedTextureBridge {
public:
    D3d11SharedTextureBridge(std::uint32_t ownerProcessId, std::string &errorOut)
        : m_ownerProcessId(ownerProcessId)
    {
        if (ownerProcessId != 0) {
            m_ownerProcess.reset(::OpenProcess(PROCESS_DUP_HANDLE, FALSE, ownerProcessId));
            if (!m_ownerProcess.valid()) {
                errorOut = "OpenProcess(" + std::to_string(ownerProcessId) +
                           ") failed: " + formatWin32Error(::GetLastError());
                return;
            }
        }
        createDevice(errorOut);
    }

    ~D3d11SharedTextureBridge() override
    {
        for (auto &[tabId, tab] : m_tabs) {
            for (SurfaceRing &ring : tab.rings) {
                ring.releaseTextures();
            }
        }
        m_tabs.clear();
    }

    bool healthy() const noexcept { return m_device != nullptr; }

    bool publishFrame(std::uint32_t tabId,
                      PaintSurface surface,
                      const SharedTextureSource &source,
                      FrameSurface &out) override
    {
        out = FrameSurface{};
        out.tabId = tabId;
        out.surface = surface;
        out.x = source.placementX;
        out.y = source.placementY;
        out.timestampUs = source.timestampUs;

        std::string error;
        if (!ensureDevice(error)) {
            out.diagnostics = kDiagnosticSharedHandleUnavailable | kDiagnosticDeviceLost;
            logStride("device", error);
            return false;
        }
        if (m_deviceLost) {
            // Every texture of the lost device is gone; the consumer learns it from the flag on
            // the first frame of the rebuilt rings.
            releaseAllTextures();
            out.diagnostics |= kDiagnosticDeviceLost;
        }

        ComPtr<ID3D11Texture2D> sourceTexture;
        HRESULT hr = openSource(source.handle, &sourceTexture);
        if (FAILED(hr)) {
            out.diagnostics |= kDiagnosticSharedHandleUnavailable;
            logStride("open", hexResult("OpenSharedResource1", hr));
            return false;
        }

        D3D11_TEXTURE2D_DESC sourceDesc{};
        sourceTexture->GetDesc(&sourceDesc);
        resolveVisibleSize(source, sourceDesc, out);
        if (out.width == 0 || out.height == 0 || out.width > kMaxSurfaceEdgePixels ||
            out.height > kMaxSurfaceEdgePixels) {
            out.diagnostics |= kDiagnosticSharedHandleUnavailable;
            logStride("size",
                      "engine frame of " + std::to_string(sourceDesc.Width) + " x " +
                          std::to_string(sourceDesc.Height) + " pixels is outside the supported range");
            return false;
        }
        out.format = sourceDesc.Format;

        SurfaceRing &ring = m_tabs[tabId].rings[surfaceIndex(surface)];
        if (!ring.allocated || ring.width != out.width || ring.height != out.height ||
            ring.format != out.format) {
            const bool rebuilt = ring.allocated;
            if (!allocateRing(ring, out.width, out.height, out.format, error)) {
                ring.releaseTextures();
                out.diagnostics |= kDiagnosticSharedHandleUnavailable;
                logStride("allocate", error);
                return false;
            }
            if (rebuilt) {
                out.diagnostics |= kDiagnosticSurfaceRecreated;
            }
        }

        std::uint64_t key = 0;
        Slot *slot = acquireSlot(ring, out.bufferIndex, key);
        if (slot == nullptr) {
            ++m_droppedFrames;
            out.diagnostics |= kDiagnosticSynchronizationTimeout;
            logStride("busy", "every surface slot is still held by the consumer; dropped " +
                                  std::to_string(m_droppedFrames) + " frames in total");
            return false;
        }

        D3D11_BOX box{};
        box.left = std::min(source.visibleX, sourceDesc.Width);
        box.top = std::min(source.visibleY, sourceDesc.Height);
        box.right = std::min(box.left + out.width, sourceDesc.Width);
        box.bottom = std::min(box.top + out.height, sourceDesc.Height);
        box.front = 0;
        box.back = 1;
        const bool wholeTexture = box.left == 0 && box.top == 0 && box.right == sourceDesc.Width &&
                                  box.bottom == sourceDesc.Height;
        m_context->CopySubresourceRegion(slot->texture.Get(),
                                         0,
                                         0,
                                         0,
                                         0,
                                         sourceTexture.Get(),
                                         0,
                                         wholeTexture ? nullptr : &box);

        const std::uint64_t publishKey = key + 1;
        // Releasing the mutex orders the copy before the consumer's acquire, so no explicit GPU
        // fence is needed.
        slot->mutex->ReleaseSync(publishKey);
        slot->acquireKey = publishKey + 1;

        hr = m_device->GetDeviceRemovedReason();
        if (hr != S_OK) {
            m_deviceLost = true;
            out.diagnostics |= kDiagnosticDeviceLost;
            logStride("device", hexResult("graphics device was lost", hr));
            return false;
        }

        out.transport = FrameTransport::SharedTexture;
        out.sharedHandle = slot->ownerHandle;
        out.syncKey = publishKey;
        return true;
    }

    void releaseSurface(std::uint32_t tabId, PaintSurface surface) override
    {
        const auto it = m_tabs.find(tabId);
        if (it != m_tabs.end()) {
            it->second.rings[surfaceIndex(surface)].releaseTextures();
        }
    }

    void releaseTab(std::uint32_t tabId) override
    {
        const auto it = m_tabs.find(tabId);
        if (it == m_tabs.end()) {
            return;
        }
        for (SurfaceRing &ring : it->second.rings) {
            ring.releaseTextures();
        }
        m_tabs.erase(it);
    }

private:
    void createDevice(std::string &errorOut)
    {
        // The default adapter is the one the engine's GPU process renders on; a texture shared
        // across adapters cannot be opened, so no adapter is chosen explicitly.
        static constexpr D3D_FEATURE_LEVEL kFeatureLevels[] = {
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
        };
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_10_0;
        HRESULT hr = ::D3D11CreateDevice(nullptr,
                                         D3D_DRIVER_TYPE_HARDWARE,
                                         nullptr,
                                         D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                         kFeatureLevels,
                                         static_cast<UINT>(std::size(kFeatureLevels)),
                                         D3D11_SDK_VERSION,
                                         &device,
                                         &level,
                                         &context);
        if (FAILED(hr)) {
            errorOut = hexResult("D3D11CreateDevice", hr);
            return;
        }
        ComPtr<ID3D11Device1> device1;
        hr = device.As(&device1);
        if (FAILED(hr)) {
            errorOut = hexResult("ID3D11Device1", hr);
            return;
        }
        m_device = device1;
        m_context = context;
        m_deviceLost = false;

        ComPtr<IDXGIDevice> dxgiDevice;
        std::string adapter = "unknown adapter";
        if (SUCCEEDED(device.As(&dxgiDevice))) {
            ComPtr<IDXGIAdapter> dxgiAdapter;
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(dxgiDevice->GetAdapter(&dxgiAdapter)) &&
                SUCCEEDED(dxgiAdapter->GetDesc(&desc))) {
                adapter = wideToUtf8(std::wstring_view(desc.Description));
            }
        }
        spdlog::info("browser worker: shared texture bridge ready on {} (owner pid {})",
                     adapter,
                     m_ownerProcessId);
    }

    bool ensureDevice(std::string &errorOut)
    {
        if (m_device != nullptr) {
            return true;
        }
        createDevice(errorOut);
        return m_device != nullptr;
    }

    HRESULT openSource(std::uint64_t handle, ID3D11Texture2D **texture)
    {
        auto *native = reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(handle));
        HRESULT hr = m_device->OpenSharedResource1(native, IID_PPV_ARGS(texture));
        if (hr == E_INVALIDARG || hr == DXGI_ERROR_INVALID_CALL) {
            // Handles that are not NT handles open only through the older entry point.
            hr = m_device->OpenSharedResource(native, IID_PPV_ARGS(texture));
        }
        return hr;
    }

    static void resolveVisibleSize(const SharedTextureSource &source,
                                   const D3D11_TEXTURE2D_DESC &desc,
                                   FrameSurface &out)
    {
        if (source.visibleWidth == 0 || source.visibleHeight == 0) {
            out.width = desc.Width;
            out.height = desc.Height;
            return;
        }
        const UINT left = std::min(source.visibleX, desc.Width);
        const UINT top = std::min(source.visibleY, desc.Height);
        out.width = std::min(source.visibleWidth, desc.Width - left);
        out.height = std::min(source.visibleHeight, desc.Height - top);
    }

    bool allocateRing(SurfaceRing &ring,
                      std::uint32_t width,
                      std::uint32_t height,
                      std::uint32_t format,
                      std::string &errorOut)
    {
        ring.releaseTextures();

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = static_cast<DXGI_FORMAT>(format);
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

        for (Slot &slot : ring.slots) {
            ComPtr<ID3D11Texture2D> texture;
            HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &texture);
            if (FAILED(hr)) {
                errorOut = hexResult("CreateTexture2D", hr);
                return false;
            }
            ComPtr<IDXGIResource1> resource;
            hr = texture.As(&resource);
            if (SUCCEEDED(hr)) {
                HANDLE shared = nullptr;
                hr = resource->CreateSharedHandle(nullptr,
                                                  DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                                  nullptr,
                                                  &shared);
                if (SUCCEEDED(hr)) {
                    slot.localHandle.reset(shared);
                }
            }
            if (SUCCEEDED(hr)) {
                hr = texture.As(&slot.mutex);
                if (FAILED(hr)) {
                    errorOut = hexResult("IDXGIKeyedMutex", hr);
                }
            }
            if (SUCCEEDED(hr)) {
                const DWORD reason = duplicateIntoOwner(slot.localHandle.get(), slot.ownerHandle);
                if (reason != ERROR_SUCCESS) {
                    hr = E_HANDLE;
                    errorOut = "DuplicateHandle into the owner process failed: " +
                               formatWin32Error(reason);
                }
            }
            if (FAILED(hr)) {
                slot.release();
                return false;
            }
            slot.texture = texture;
        }
        ring.width = width;
        ring.height = height;
        ring.format = format;
        ring.nextSlot = 0;
        ring.allocated = true;
        return true;
    }

    DWORD duplicateIntoOwner(HANDLE localHandle, std::uint64_t &ownerHandleOut)
    {
        if (!m_ownerProcess.valid()) {
            ownerHandleOut = reinterpret_cast<std::uint64_t>(localHandle);
            return ERROR_SUCCESS;
        }
        HANDLE remote = nullptr;
        if (!::DuplicateHandle(::GetCurrentProcess(),
                               localHandle,
                               m_ownerProcess.get(),
                               &remote,
                               0,
                               FALSE,
                               DUPLICATE_SAME_ACCESS)) {
            return ::GetLastError();
        }
        ownerHandleOut = reinterpret_cast<std::uint64_t>(remote);
        return ERROR_SUCCESS;
    }

    /// Takes the mutex of the first slot that is not being read and returns the slot with the key
    /// it was acquired by, or returns null while the consumer holds every slot.
    ///
    /// A slot whose frame nobody opened is taken back instead of waited for: the key of that frame
    /// still owns its mutex, so replacing the frame costs nothing. That keeps a consumer free to
    /// skip a frame without touching its texture. The key of a replaced frame is never issued
    /// again, so a consumer that reaches the old descriptor finds its acquire timing out.
    Slot *acquireSlot(SurfaceRing &ring, std::uint32_t &indexOut, std::uint64_t &keyOut)
    {
        for (std::uint32_t i = 0; i < kSurfaceRingSize; ++i) {
            const std::uint32_t index = (ring.nextSlot + i) % kSurfaceRingSize;
            Slot &slot = ring.slots[index];
            // WAIT_TIMEOUT and WAIT_ABANDONED carry success severity, so FAILED() cannot decide.
            std::uint64_t key = slot.acquireKey;
            HRESULT hr = slot.mutex->AcquireSync(key, 0);
            if (hr != S_OK && hr != WAIT_ABANDONED && slot.acquireKey != 0) {
                key = slot.acquireKey - 1;
                hr = slot.mutex->AcquireSync(key, 0);
            }
            if (hr == S_OK || hr == WAIT_ABANDONED) {
                indexOut = index;
                keyOut = key;
                ring.nextSlot = (index + 1) % kSurfaceRingSize;
                return &slot;
            }
        }
        return nullptr;
    }

    void releaseAllTextures()
    {
        for (auto &[tabId, tab] : m_tabs) {
            for (SurfaceRing &ring : tab.rings) {
                ring.releaseTextures();
            }
        }
    }

    void logStride(std::string_view channel, const std::string &message)
    {
        std::uint32_t &count = m_logCounts[std::string(channel)];
        ++count;
        if (count == 1 || count % kLogStride == 0) {
            spdlog::warn("browser worker: shared texture frame dropped ({}, occurrence {}): {}",
                         channel,
                         count,
                         message);
        }
    }

    std::uint32_t m_ownerProcessId = 0;
    KernelHandle m_ownerProcess;
    ComPtr<ID3D11Device1> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    std::unordered_map<std::uint32_t, TabTextures> m_tabs;
    std::unordered_map<std::string, std::uint32_t> m_logCounts;
    std::uint64_t m_droppedFrames = 0;
    bool m_deviceLost = false;
};

} // namespace

std::unique_ptr<SharedTextureBridge> createSharedTextureBridge(std::uint32_t ownerProcessId,
                                                               std::string &errorOut)
{
    auto bridge = std::make_unique<D3d11SharedTextureBridge>(ownerProcessId, errorOut);
    if (!bridge->healthy()) {
        return nullptr;
    }
    return bridge;
}

} // namespace castor::platform::browser
