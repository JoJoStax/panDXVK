#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif
#include "../dxvk/dxvk_format.h"
#include "util_env.h"
#include "util_bc_decode.h"
#include "util_astc_encode.h"

namespace dxvk::util {

  /**
   * \brief Checks if a DXGI format is a BC compressed format
   *
   * Two ranges, not one: DXGI places BC1..BC5 at 70..84, then 9 non-BC
   * packed formats (85..93: B5G6R5, B5G5R5A1, B8G8R8A8/X8 and their
   * TYPELESS/SRGB/R10G10B10_XR variants), then BC6H..BC7 at 94..99.
   * A single ``>= && <=`` over 70..99 would admit all 9 — including
   * DXGI_FORMAT_B8G8R8A8_UNORM (0x57), the common back-buffer format.
   * Verified against mingw dxgiformat.h (BC5_SNORM=0x54, BC6H_TYPELESS=0x5e).
   *
   * NB: ``format >= 70 && format <= 84`` alone is wrong — it silently
   * drops BC6H and BC7 (94..99).
   */
  inline bool isBcFormat(DXGI_FORMAT format) {
    return (format >= DXGI_FORMAT_BC1_TYPELESS
         && format <= DXGI_FORMAT_BC5_SNORM)
        || (format >= DXGI_FORMAT_BC6H_TYPELESS
         && format <= DXGI_FORMAT_BC7_UNORM_SRGB);
  }


  /**
   * \brief Checks if a VkFormat is a BC compressed format
   */
  inline bool isBcFormat(VkFormat format) {
    return format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK
        && format <= VK_FORMAT_BC7_SRGB_BLOCK;
  }


  /**
   * \brief Maps a VkFormat BC to its BcFormat enum
   */
  inline BcFormat vkFormatToBcFormat(VkFormat format) {
    switch (format) {
      case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
      case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        return BcFormat::BC1;

      case VK_FORMAT_BC2_UNORM_BLOCK:
      case VK_FORMAT_BC2_SRGB_BLOCK:
        return BcFormat::BC2;

      case VK_FORMAT_BC3_UNORM_BLOCK:
      case VK_FORMAT_BC3_SRGB_BLOCK:
        return BcFormat::BC3;

      case VK_FORMAT_BC4_UNORM_BLOCK:
      case VK_FORMAT_BC4_SNORM_BLOCK:
        return BcFormat::BC4;

      case VK_FORMAT_BC5_UNORM_BLOCK:
      case VK_FORMAT_BC5_SNORM_BLOCK:
        return BcFormat::BC5;

      case VK_FORMAT_BC6H_UFLOAT_BLOCK:
      case VK_FORMAT_BC6H_SFLOAT_BLOCK:
        return BcFormat::BC6H;

      case VK_FORMAT_BC7_UNORM_BLOCK:
      case VK_FORMAT_BC7_SRGB_BLOCK:
        return BcFormat::BC7;

      default:
        return BcFormat::BC1; // fallback
    }
  }


  /**
   * \brief Maps a VkFormat BC to its ASTC VkFormat equivalent
   */
  inline VkFormat bcToAstcFormat(VkFormat bcFormat) {
    switch (bcFormat) {
      // BC1 → ASTC 4x4
      case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
      case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      // BC2 → ASTC 4x4
      case VK_FORMAT_BC2_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case VK_FORMAT_BC2_SRGB_BLOCK:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      // BC3 → ASTC 4x4
      case VK_FORMAT_BC3_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case VK_FORMAT_BC3_SRGB_BLOCK:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      // BC4 → ASTC 4x4
      case VK_FORMAT_BC4_UNORM_BLOCK:
      case VK_FORMAT_BC4_SNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;

      // BC5 → ASTC 4x4
      case VK_FORMAT_BC5_UNORM_BLOCK:
      case VK_FORMAT_BC5_SNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;

      // BC6H (HDR float RGB) → ASTC 4x4 LDR (approximation).
      // Must match the 4x4 encoder: a 6x6 mapping would misinterpret
      // the transcoded blocks (different texel footprint/count).
      // HDR range is clamped (see decodeBc6hBlock).
      case VK_FORMAT_BC6H_UFLOAT_BLOCK:
      case VK_FORMAT_BC6H_SFLOAT_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;

      // BC7 → ASTC 4x4
      case VK_FORMAT_BC7_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case VK_FORMAT_BC7_SRGB_BLOCK:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      default:
        return VK_FORMAT_UNDEFINED;
    }
  }


  /**
   * \brief Maps a DXGI BC format to its ASTC equivalent
   *
   * \param [in] bcFormat  BC format
   * \returns Corresponding ASTC VkFormat, or VK_FORMAT_UNDEFINED
   */
  inline VkFormat bcToAstcFormat(DXGI_FORMAT bcFormat) {
    switch (bcFormat) {
      // BC1 (0.5 B/px, RGB/RGBA) → ASTC 4x4 (1 B/px)
      case DXGI_FORMAT_BC1_TYPELESS:
      case DXGI_FORMAT_BC1_UNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case DXGI_FORMAT_BC1_UNORM_SRGB:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      // BC2 (1 B/px, RGBA) → ASTC 4x4
      case DXGI_FORMAT_BC2_TYPELESS:
      case DXGI_FORMAT_BC2_UNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case DXGI_FORMAT_BC2_UNORM_SRGB:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      // BC3 (1 B/px, RGBA) → ASTC 4x4
      case DXGI_FORMAT_BC3_TYPELESS:
      case DXGI_FORMAT_BC3_UNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case DXGI_FORMAT_BC3_UNORM_SRGB:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      // BC4 (0.5 B/px, R) → ASTC 4x4
      case DXGI_FORMAT_BC4_TYPELESS:
      case DXGI_FORMAT_BC4_UNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case DXGI_FORMAT_BC4_SNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;

      // BC5 (1 B/px, RG) → ASTC 4x4
      case DXGI_FORMAT_BC5_TYPELESS:
      case DXGI_FORMAT_BC5_UNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case DXGI_FORMAT_BC5_SNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;

      // BC6H (1 B/px, RGB float) → ASTC 4x4 LDR (approximation).
      // Must match the 4x4 encoder (see VkFormat overload note above).
      case DXGI_FORMAT_BC6H_TYPELESS:
      case DXGI_FORMAT_BC6H_UF16:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case DXGI_FORMAT_BC6H_SF16:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;

      // BC7 (1 B/px, RGBA) → ASTC 4x4
      case DXGI_FORMAT_BC7_TYPELESS:
      case DXGI_FORMAT_BC7_UNORM:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
      case DXGI_FORMAT_BC7_UNORM_SRGB:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;

      default:
        return VK_FORMAT_UNDEFINED;
    }
  }


  /**
   * \brief Maps a DXGI BC format to its BcFormat enum
   */
  inline BcFormat dxgiToBcFormat(DXGI_FORMAT format) {
    switch (format) {
      case DXGI_FORMAT_BC1_TYPELESS:
      case DXGI_FORMAT_BC1_UNORM:
      case DXGI_FORMAT_BC1_UNORM_SRGB:
        return BcFormat::BC1;

      case DXGI_FORMAT_BC2_TYPELESS:
      case DXGI_FORMAT_BC2_UNORM:
      case DXGI_FORMAT_BC2_UNORM_SRGB:
        return BcFormat::BC2;

      case DXGI_FORMAT_BC3_TYPELESS:
      case DXGI_FORMAT_BC3_UNORM:
      case DXGI_FORMAT_BC3_UNORM_SRGB:
        return BcFormat::BC3;

      case DXGI_FORMAT_BC4_TYPELESS:
      case DXGI_FORMAT_BC4_UNORM:
      case DXGI_FORMAT_BC4_SNORM:
        return BcFormat::BC4;

      case DXGI_FORMAT_BC5_TYPELESS:
      case DXGI_FORMAT_BC5_UNORM:
      case DXGI_FORMAT_BC5_SNORM:
        return BcFormat::BC5;

      case DXGI_FORMAT_BC6H_TYPELESS:
      case DXGI_FORMAT_BC6H_UF16:
      case DXGI_FORMAT_BC6H_SF16:
        return BcFormat::BC6H;

      case DXGI_FORMAT_BC7_TYPELESS:
      case DXGI_FORMAT_BC7_UNORM:
      case DXGI_FORMAT_BC7_UNORM_SRGB:
        return BcFormat::BC7;

      default:
        return BcFormat::BC1; // fallback
    }
  }


  /**
   * \brief Transcodes BC compressed data to ASTC
   *
   * \param [in]  bcFormat     Original BC DXGI format
   * \param [in]  srcData      Source BC compressed data
   * \param [in]  width        Image width in pixels
   * \param [in]  height       Image height in pixels
   * \param [in]  srcRowPitch  Source row pitch in bytes
   * \param [out] dstData      Destination ASTC data
   * \param [in]  dstRowPitch  Destination row pitch in bytes
   */
  /**
   * \brief Fused per-block BC→ASTC transcode core (no RGBA8 intermediate)
   *
   * Decodes one 4x4 BC block to a 64-byte stack buffer, applies the
   * SNORM→UNORM remap, and encodes straight to ASTC. Eliminates the old
   * width*height*4 heap intermediate (~33 MB at 4K) and halves memory
   * traffic vs the decode-full-image / encode-full-image two-pass path.
   *
   * Edge handling is bit-identical to the old path: decodeBcImage dropped
   * out-of-bounds pixels when writing the RGBA image, and
   * encodeAstcImage4x4 re-gathered with clamp-to-edge. The fused loop
   * gathers from the decoded block with the same clamp, so the encoder
   * sees exactly the same 16 pixels per block.
   *
   * \param [in] bc             Source BC format
   * \param [in] remapR         Remap R channel SNORM→UNORM (BC4/BC5 SNORM)
   * \param [in] remapG         Remap G channel SNORM→UNORM (BC5 SNORM)
   * \param [in] bc6hSigned     BC6H SFLOAT (signed) vs UFLOAT decode
   * \param [in] srcData        Source BC data
   * \param [in] width          Image width in pixels
   * \param [in] height         Image height in pixels
   * \param [in] srcBlockPitch  Source block pitch in bytes (0 = derive)
   * \param [out] dstData       Destination ASTC data
   * \param [in] dstRowPitch    Destination row pitch in bytes (0 = derive)
   */
  namespace astc_accel {

    inline uint64_t fnv1aUpdate(uint64_t h, const void* data, size_t len) {
      const uint8_t* p = static_cast<const uint8_t*>(data);
      for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
      }
      return h;
    }

    inline void makeDir(const std::string& path) {
#ifdef _WIN32
      _mkdir(path.c_str());
#else
      mkdir(path.c_str(), 0755);
#endif
    }

    inline std::string getCacheRoot() {
      std::string mode = env::getEnvVar("PANDXVK_ASTC_CACHE");
      if (mode == "0")
        return std::string();

      std::string dir = env::getEnvVar("PANDXVK_ASTC_CACHE_DIR");
      if (dir.empty()) {
        std::string stateDir = env::getEnvVar("DXVK_STATE_CACHE_PATH");
        if (!stateDir.empty())
          dir = stateDir + "/astc-cache";
      }
      if (dir.empty()) {
        std::string localApp = env::getEnvVar("LOCALAPPDATA");
        if (!localApp.empty())
          dir = localApp + "/pandxvk-astc-cache";
      }
      if (dir.empty())
        dir = "pandxvk-astc-cache";

      makeDir(dir);
      return dir;
    }

    inline std::string cacheRoot() {
      static const std::string root = getCacheRoot();
      return root;
    }

    inline bool readCached(uint64_t hash, uint32_t blockWidth, uint32_t blockHeight,
                           uint8_t* dstData, VkDeviceSize dstRowPitch) {
      const std::string root = cacheRoot();
      if (root.empty())
        return false;

      char rel[64];
      std::snprintf(rel, sizeof(rel), "/%02x/%016llx.astc",
        static_cast<unsigned>((hash >> 56) & 0xFF),
        static_cast<unsigned long long>(hash));

      FILE* f = std::fopen((root + rel).c_str(), "rb");
      if (!f)
        return false;

      struct Header {
        uint32_t magic;
        uint32_t blockWidth;
        uint32_t blockHeight;
        uint32_t version;
      } hdr;

      const size_t rowBytes = static_cast<size_t>(blockWidth) * 16;
      bool ok = std::fread(&hdr, sizeof(hdr), 1, f) == 1
             && hdr.magic == 0x31414E50u /* "PNA1" */
             && hdr.version == 1u
             && hdr.blockWidth == blockWidth
             && hdr.blockHeight == blockHeight;

      if (ok) {
        if (dstRowPitch == rowBytes) {
          ok = std::fread(dstData, rowBytes, blockHeight, f) == blockHeight;
        } else {
          for (uint32_t by = 0; by < blockHeight && ok; by++) {
            ok = std::fread(dstData + static_cast<VkDeviceSize>(by) * dstRowPitch,
                            rowBytes, 1, f) == 1;
          }
        }
      }

      std::fclose(f);
      return ok;
    }

    inline void writeCached(uint64_t hash, uint32_t blockWidth, uint32_t blockHeight,
                            const uint8_t* dstData, VkDeviceSize dstRowPitch) {
      const std::string root = cacheRoot();
      if (root.empty())
        return;

      char shard[16];
      std::snprintf(shard, sizeof(shard), "/%02x",
        static_cast<unsigned>((hash >> 56) & 0xFF));
      const std::string shardDir = root + shard;
      makeDir(shardDir);

      char name[64];
      std::snprintf(name, sizeof(name), "/%016llx.astc",
        static_cast<unsigned long long>(hash));
      const std::string finalPath = shardDir + name;
      const std::string tmpPath = finalPath + ".tmp";

      FILE* f = std::fopen(tmpPath.c_str(), "wb");
      if (!f)
        return;

      struct Header {
        uint32_t magic;
        uint32_t blockWidth;
        uint32_t blockHeight;
        uint32_t version;
      } hdr = { 0x31414E50u, blockWidth, blockHeight, 1u };

      const size_t rowBytes = static_cast<size_t>(blockWidth) * 16;
      bool ok = std::fwrite(&hdr, sizeof(hdr), 1, f) == 1;
      if (ok) {
        if (dstRowPitch == rowBytes) {
          ok = std::fwrite(dstData, rowBytes, blockHeight, f) == blockHeight;
        } else {
          for (uint32_t by = 0; by < blockHeight && ok; by++) {
            ok = std::fwrite(dstData + static_cast<VkDeviceSize>(by) * dstRowPitch,
                             rowBytes, 1, f) == 1;
          }
        }
      }

      std::fclose(f);
      if (ok) {
        std::remove(finalPath.c_str());
        std::rename(tmpPath.c_str(), finalPath.c_str());
      } else {
        std::remove(tmpPath.c_str());
      }
    }

    /**
     * \brief Persistent worker thread pool for BC->ASTC transcoding.
     *
     * Intentionally heap-leaked singleton so worker threads never deadlock
     * during Windows/Wine DLL detach (DllMain DLL_PROCESS_DETACH).
     */
    class ThreadPool {
    public:
      ThreadPool() {
        uint32_t hw = std::thread::hardware_concurrency();
        if (hw < 2) hw = 2;
        if (hw > 8) hw = 8;
        m_workerCount = hw - 1;
        m_workers.reserve(m_workerCount);
        for (uint32_t i = 0; i < m_workerCount; i++) {
          m_workers.emplace_back([this]() { workerLoop(); });
        }
      }

      uint32_t totalThreads() const { return m_workerCount + 1; }

      void dispatch(uint32_t blockHeight, const std::function<void(uint32_t, uint32_t)>& fn) {
        std::lock_guard<std::mutex> dispatchLock(m_dispatchMutex);

        const uint32_t nThreads = std::min(totalThreads(), blockHeight);
        const uint32_t rowsPerBand = (blockHeight + nThreads - 1) / nThreads;
        const uint32_t workerBands = (nThreads > 1) ? (nThreads - 1) : 0;

        {
          std::lock_guard<std::mutex> lock(m_mutex);
          m_fn = &fn;
          m_blockHeight = blockHeight;
          m_rowsPerBand = rowsPerBand;
          m_nextBand = 0;
          m_workerBands = workerBands;
          m_remaining = workerBands;
          m_epoch++;
        }

        if (workerBands > 0)
          m_cv.notify_all();

        // Calling thread executes the final band directly to avoid idle wait.
        const uint32_t callerBegin = workerBands * rowsPerBand;
        if (callerBegin < blockHeight)
          fn(callerBegin, std::min(callerBegin + rowsPerBand, blockHeight));

        if (workerBands > 0) {
          std::unique_lock<std::mutex> lock(m_mutex);
          m_doneCv.wait(lock, [this]() { return m_remaining == 0; });
        }
      }

    private:
      void workerLoop() {
        uint64_t seenEpoch = 0;
        while (true) {
          const std::function<void(uint32_t, uint32_t)>* fn = nullptr;
          uint32_t byBegin = 0;
          uint32_t byEnd = 0;
          {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this, &seenEpoch]() {
              return m_epoch != seenEpoch && m_nextBand < m_workerBands;
            });
            seenEpoch = m_epoch;
            const uint32_t band = m_nextBand++;
            byBegin = band * m_rowsPerBand;
            byEnd = std::min(byBegin + m_rowsPerBand, m_blockHeight);
            fn = m_fn;
          }

          if (fn && byBegin < byEnd)
            (*fn)(byBegin, byEnd);

          {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (--m_remaining == 0)
              m_doneCv.notify_one();
          }
        }
      }

      uint32_t m_workerCount = 0;
      std::vector<std::thread> m_workers;
      std::mutex m_dispatchMutex;
      std::mutex m_mutex;
      std::condition_variable m_cv;
      std::condition_variable m_doneCv;
      const std::function<void(uint32_t, uint32_t)>* m_fn = nullptr;
      uint32_t m_blockHeight = 0;
      uint32_t m_rowsPerBand = 0;
      uint32_t m_nextBand = 0;
      uint32_t m_workerBands = 0;
      uint32_t m_remaining = 0;
      uint64_t m_epoch = 0;
    };

    inline ThreadPool& pool() {
      static ThreadPool* instance = new ThreadPool();
      return *instance;
    }

  } // namespace astc_accel


  inline void transcodeBcBlocksToAstc(
          BcFormat       bc,
          bool           remapR,
          bool           remapG,
          bool           bc6hSigned,
    const uint8_t*       srcData,
          uint32_t       width,
          uint32_t       height,
          uint32_t       srcBlockPitch,
          uint8_t*       dstData,
          VkDeviceSize   dstRowPitch) {
    const uint32_t blockSizeBytes =
      (bc == BcFormat::BC1 || bc == BcFormat::BC4) ? 8 : 16;

    const uint32_t blockWidth  = (width + 3) / 4;
    const uint32_t blockHeight = (height + 3) / 4;

    if (srcBlockPitch == 0)
      srcBlockPitch = blockWidth * blockSizeBytes;
    if (dstRowPitch == 0)
      dstRowPitch = static_cast<VkDeviceSize>(blockWidth) * 16;

    // panDXVK: band the block rows across worker threads.
    //
    // One 4x4 ASTC block is encoded from its own 16 decoded texels and
    // written to its own 16 bytes, so block rows are independent and the
    // split is bit-exact - the output bytes are identical to the serial
    // loop. Measured on Mali-G52 (Gustave, v12 logs) this loop ran at
    // 7-10 MB/s single threaded and was 95% (Silksong, BC7) and 99%
    // (Nine Sols, BC3) of all transcode time, with the worst single
    // texture holding the render thread for 5651ms.
    //
    // The three scratch buffers move INSIDE the band lambda. Declared at
    // function scope they would be shared by every worker and the encode
    // would race on them; per-band private copies keep each block seeing
    // exactly the bytes it saw when the loop was serial.
    auto encodeBand = [=] (uint32_t byBegin, uint32_t byEnd) {
      uint8_t decoded[64];    // one 4x4 RGBA8 block from the BC decoder
      uint8_t encPixels[64];  // clamp-gathered input for the ASTC encoder
      uint8_t astcBlock[16];

      for (uint32_t by = byBegin; by < byEnd; by++) {
        for (uint32_t bx = 0; bx < blockWidth; bx++) {
          const uint8_t* srcBlock = srcData
            + static_cast<VkDeviceSize>(by) * srcBlockPitch
            + static_cast<VkDeviceSize>(bx) * blockSizeBytes;

          decodeBcBlock(bc, srcBlock, decoded, bc6hSigned);

          // Gather with clamp-to-edge. Interior blocks (the common case)
          // encode straight from the decoded pixels; edge blocks replicate
          // the border pixel exactly like encodeAstcImage4x4's gather.
          const uint8_t* encSrc = decoded;
          if (bx * 4 + 4 > width || by * 4 + 4 > height) {
            for (uint32_t py = 0; py < 4; py++) {
              const uint32_t cy = std::min(by * 4 + py, height - 1) - by * 4;
              for (uint32_t px = 0; px < 4; px++) {
                const uint32_t cx = std::min(bx * 4 + px, width - 1) - bx * 4;
                const uint32_t s = (cy * 4 + cx) * 4;
                const uint32_t d = (py * 4 + px) * 4;
                encPixels[d + 0] = decoded[s + 0];
                encPixels[d + 1] = decoded[s + 1];
                encPixels[d + 2] = decoded[s + 2];
                encPixels[d + 3] = decoded[s + 3];
              }
            }
            encSrc = encPixels;
          }

          // SNORM→UNORM remap for BC4/BC5 SNORM. BC4_SNORM stores signed
          // normalized values ([-1,1]) as uint8 bytes in R; BC5_SNORM in
          // R and G. ASTC is UNORM-only: unorm = (int8_t)snorm + 128.
          // Per-pixel function, so remap-after-gather == remap-then-gather.
          if (remapR || remapG) {
            if (encSrc != encPixels)
              std::memcpy(encPixels, decoded, sizeof(encPixels));
            for (uint32_t i = 0; i < 16; i++) {
              uint8_t* px = encPixels + i * 4;
              if (remapR)
                px[0] = static_cast<uint8_t>(static_cast<int8_t>(px[0]) + 128);
              if (remapG)
                px[1] = static_cast<uint8_t>(static_cast<int8_t>(px[1]) + 128);
            }
            encSrc = encPixels;
          }

          encodeAstcBlock4x4(encSrc, astcBlock);
          std::memcpy(
            dstData + static_cast<VkDeviceSize>(by) * dstRowPitch + bx * 16,
            astcBlock, sizeof(astcBlock));
        }
      }
    };

    const VkDeviceSize totalBlocks =
      static_cast<VkDeviceSize>(blockWidth) * blockHeight;

    // Content-addressed disk cache for non-trivial textures (>= 256 blocks = 4 KiB ASTC).
    // Eliminates repeated CPU BC->ASTC re-encoding across launches.
    const bool useCache = totalBlocks >= 256 && !astc_accel::cacheRoot().empty();
    uint64_t cacheHash = 0;
    if (useCache) {
      cacheHash = 14695981039346656037ULL;
      const uint32_t meta[6] = {
        static_cast<uint32_t>(bc),
        static_cast<uint32_t>(remapR),
        static_cast<uint32_t>(remapG),
        static_cast<uint32_t>(bc6hSigned),
        width,
        height
      };
      cacheHash = astc_accel::fnv1aUpdate(cacheHash, meta, sizeof(meta));
      const size_t srcRowBytes = static_cast<size_t>(blockWidth) * blockSizeBytes;
      for (uint32_t by = 0; by < blockHeight; by++) {
        cacheHash = astc_accel::fnv1aUpdate(
          cacheHash,
          srcData + static_cast<VkDeviceSize>(by) * srcBlockPitch,
          srcRowBytes);
      }
      if (astc_accel::readCached(cacheHash, blockWidth, blockHeight, dstData, dstRowPitch)) {
        return;
      }
    }

    // Small mips stay serial; larger mips dispatch across the persistent worker pool
    // (microsecond wake overhead vs millisecond std::thread spawn/join per texture).
    if (blockHeight < 16 || totalBlocks < 512) {
      encodeBand(0, blockHeight);
    } else {
      std::function<void(uint32_t, uint32_t)> bandFn = encodeBand;
      astc_accel::pool().dispatch(blockHeight, bandFn);
    }

    if (useCache) {
      astc_accel::writeCached(cacheHash, blockWidth, blockHeight, dstData, dstRowPitch);
    }

    // Periodic stats dumps. This is the one function both callers reach —
    // transcodeBcToAstc() (DXGI) and the VkFormat transcodeBcToAstcAlloc()
    // both end here, whereas the VkFormat overload skips transcodeBcToAstc()
    // entirely — so it is the only place that reports every transcode.
    if (bc == BcFormat::BC7) {
      static std::atomic<uint32_t> bc7CallCount{0};
      if (++bc7CallCount % 1000 == 0 && Logger::logLevel() >= LogLevel::Debug)
        bc7Stats().dump();
    }

    static std::atomic<uint32_t> astcCallCount{0};
    if (++astcCallCount % 10000 == 0 && Logger::logLevel() >= LogLevel::Debug)
      astcStats().dump();
  }


  inline void transcodeBcToAstc(
          DXGI_FORMAT    bcFormat,
    const uint8_t*       srcData,
          uint32_t       width,
          uint32_t       height,
          VkDeviceSize   srcRowPitch,
          uint8_t*       dstData,
          VkDeviceSize   dstRowPitch) {
    BcFormat bc = dxgiToBcFormat(bcFormat);

    const bool remapR =
      bcFormat == DXGI_FORMAT_BC4_SNORM || bcFormat == DXGI_FORMAT_BC5_SNORM;
    const bool remapG = bcFormat == DXGI_FORMAT_BC5_SNORM;
    const bool bc6hSigned = bcFormat == DXGI_FORMAT_BC6H_SF16;

    transcodeBcBlocksToAstc(bc, remapR, remapG, bc6hSigned,
      srcData, width, height,
      static_cast<uint32_t>(srcRowPitch),
      dstData, dstRowPitch);
  }


  /**
   * \brief Computes the size of ASTC 4x4 compressed data
   *
   * \param [in] width   Image width
   * \param [in] height  Image height
   * \returns Size in bytes
   */
  inline VkDeviceSize computeAstcImageDataSize(uint32_t width, uint32_t height) {
    uint32_t blockWidth  = (width + 3) / 4;
    uint32_t blockHeight = (height + 3) / 4;
    return static_cast<VkDeviceSize>(blockWidth) * blockHeight * 16;
  }


  /**
   * \brief Transcodes BC data to ASTC 4x4, heap-allocated result
   *
   * Returns nullptr on failure. Caller owns the result.
   * Use this instead of the void overload when the caller
   * needs to hold the transcoded data across scope boundaries.
   *
   * \param [in]  bcFormat    Source BC format (DXGI_FORMAT_BC1..BC7)
   * \param [in]  srcData     Source BC data
   * \param [in]  width       Image width in pixels
   * \param [in]  height      Image height in pixels
   * \param [in]  srcRowPitch Source row pitch in bytes
   * \returns Heap-allocated ASTC 4x4 data, or nullptr on failure
   */
  inline std::unique_ptr<uint8_t[]> transcodeBcToAstcAlloc(
          DXGI_FORMAT    bcFormat,
    const uint8_t*       srcData,
          uint32_t       width,
          uint32_t       height,
          VkDeviceSize   srcRowPitch) {
    VkDeviceSize dstSize = computeAstcImageDataSize(width, height);
    auto dstData = std::make_unique<uint8_t[]>(static_cast<size_t>(dstSize));

    // Destination row pitch must be the ASTC block row size
    // ((width+3)/4)*16, NOT width*4 — those differ whenever
    // width is not a multiple of 4. 0 = let the core derive it.
    transcodeBcToAstc(bcFormat, srcData, width, height,
                      srcRowPitch, dstData.get(), 0);

    return dstData;
  }


  /**
   * \brief Transcodes BC data to ASTC 4x4, heap-allocated result (VkFormat overload)
   *
   * \param [in]  bcFormat    Source BC VkFormat
   * \param [in]  srcData     Source BC data
   * \param [in]  width       Image width in pixels
   * \param [in]  height      Image height in pixels
   * \param [in]  srcRowPitch Source row pitch in bytes
   * \returns Heap-allocated ASTC 4x4 data, or nullptr on failure
   */
  inline std::unique_ptr<uint8_t[]> transcodeBcToAstcAlloc(
          VkFormat         bcFormat,
    const uint8_t*         srcData,
          uint32_t         width,
          uint32_t         height,
          VkDeviceSize     srcRowPitch) {
    VkDeviceSize dstSize = computeAstcImageDataSize(width, height);
    auto dstData = std::make_unique<uint8_t[]>(static_cast<size_t>(dstSize));

    BcFormat bc = vkFormatToBcFormat(bcFormat);

    // SNORM remap was previously missing on this path — the fused core
    // applies it, so BC4/BC5 SNORM now behave like the DXGI overload.
    const bool remapR =
      bcFormat == VK_FORMAT_BC4_SNORM_BLOCK || bcFormat == VK_FORMAT_BC5_SNORM_BLOCK;
    const bool remapG = bcFormat == VK_FORMAT_BC5_SNORM_BLOCK;
    const bool bc6hSigned = bcFormat == VK_FORMAT_BC6H_SFLOAT_BLOCK;

    transcodeBcBlocksToAstc(bc, remapR, remapG, bc6hSigned,
      srcData, width, height,
      static_cast<uint32_t>(srcRowPitch),
      dstData.get(), 0);

    return dstData;
  }

}
