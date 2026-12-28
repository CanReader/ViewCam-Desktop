#include "virtualcam/V4L2LoopbackWriter.h"
#include "analytics/Analytics.h"
#include "core/Logger.h"

#include <QProcess>
#include <QPainter>
#include <QFont>
#include <QFontMetrics>

#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/videodev2.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <thread>

#ifdef VIEWCAM_HAVE_FFMPEG
extern "C" {
#include <libswscale/swscale.h>
}
#endif

V4L2LoopbackWriter::V4L2LoopbackWriter(QObject *parent)
    : QObject(parent)
{
}

V4L2LoopbackWriter::~V4L2LoopbackWriter() {
    close();
}

namespace {
// Report how the virtual camera came up. This is the single most valuable
// desktop metric we do not otherwise have: an install that never gets past
// v4l2loopback is a user who downloaded ViewCam and could never use it, and
// nothing in a download count reveals that.
//
// The device PATH is deliberately never sent — only the outcome.
void reportVirtualCam(const char *status) {
    Analytics::instance().capture(
        QStringLiteral("virtualcam_status"),
        {{QStringLiteral("status"), QString::fromLatin1(status)}});
}
} // namespace

bool V4L2LoopbackWriter::open(const std::string &device) {
    if (m_fd >= 0) {
        VC_WARN("Virtual camera already open: {}", m_devicePath);
        return true;
    }

    m_lastError.clear();
    std::string path = device;
    if (path.empty() && !detectDevice(path)) {
        if (!ensureModuleLoaded()) {
            // Distinguishes "package not installed" from "user cancelled the
            // pkexec prompt" — different problems needing different fixes.
            reportVirtualCam(m_moduleInstalled ? "modprobe_failed"
                                               : "not_installed");
            return false;
        }

        // wait for udev to create the device node
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        if (!detectDevice(path)) {
            VC_ERROR("v4l2loopback module loaded but no device appeared");
            m_lastError = "v4l2loopback loaded but no device appeared";
            reportVirtualCam("no_device");
            return false;
        }
    }

    m_fd = ::open(path.c_str(), O_WRONLY);
    if (m_fd < 0) {
        VC_ERROR("Failed to open {}: {}", path, strerror(errno));
        m_lastError = "Cannot open " + path + ": " + strerror(errno);
        reportVirtualCam(errno == EACCES ? "permission_denied" : "open_failed");
        return false;
    }

    m_devicePath = path;
    m_formatSet = false;
    m_announced = false;
    m_disabled = false;
    VC_INFO("Virtual camera opened: {}", m_devicePath);
    reportVirtualCam("ok");
    return true;
}

void V4L2LoopbackWriter::close() {
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
        m_formatSet = false;
        m_width = 0;
        m_height = 0;
        m_requestedWidth = 0;
        m_requestedHeight = 0;
        VC_INFO("Virtual camera closed");
    }
#ifdef VIEWCAM_HAVE_FFMPEG
    if (m_sws) {
        sws_freeContext(m_sws);
        m_sws = nullptr;
    }
#endif
}

bool V4L2LoopbackWriter::isOpen() const {
    return m_fd >= 0;
}

std::string V4L2LoopbackWriter::devicePath() const {
    return m_devicePath;
}

bool V4L2LoopbackWriter::isModuleLoaded() const {
    return std::filesystem::exists("/sys/module/v4l2loopback");
}

bool V4L2LoopbackWriter::ensureModuleLoaded() {
    if (isModuleLoaded()) {
        VC_DEBUG("v4l2loopback module already loaded");
        m_moduleInstalled = true;
        return true;
    }

    QProcess modinfo;
    modinfo.start("modinfo", {"v4l2loopback"});
    modinfo.waitForFinished(5000);
    if (modinfo.exitCode() != 0) {
        VC_ERROR("v4l2loopback is not installed. "
                 "Install it with: sudo pacman -S v4l2loopback-dkms");
        m_lastError = "v4l2loopback is not installed";
        m_moduleInstalled = false;
        return false;
    }
    m_moduleInstalled = true;

    VC_INFO("Loading v4l2loopback module...");

    // Load the module AND persist it (modules-load.d + modprobe.d) in the
    // same privileged call, so the password prompt happens once per machine
    // instead of on every boot — the module otherwise vanishes on reboot and
    // the next launch silently needs auth again.
    static const char *kLoadAndPersist =
        "modprobe v4l2loopback video_nr=10 card_label=ViewCam exclusive_caps=1"
        " && mkdir -p /etc/modules-load.d /etc/modprobe.d"
        " && echo v4l2loopback > /etc/modules-load.d/viewcam-v4l2loopback.conf"
        " && echo 'options v4l2loopback video_nr=10 card_label=ViewCam"
        " exclusive_caps=1' > /etc/modprobe.d/viewcam-v4l2loopback.conf"
        " && mkdir -p /etc/udev/rules.d"
        " && echo 'SUBSYSTEM==\"video4linux\", ATTR{name}==\"ViewCam\","
        " RUN+=\"/bin/chgrp video /sys%p/uevent\","
        " RUN+=\"/bin/chmod 0664 /sys%p/uevent\"'"
        " > /etc/udev/rules.d/70-viewcam-v4l2loopback.rules"
        " && udevadm control --reload"
        " && udevadm trigger --subsystem-match=video4linux";

    QProcess pkexec;
    pkexec.start("pkexec", {"/bin/sh", "-c", kLoadAndPersist});
    if (!pkexec.waitForStarted(5000)) {
        VC_ERROR("Failed to load v4l2loopback: pkexec unavailable");
        m_lastError = "pkexec not found. Run: sudo modprobe v4l2loopback "
                      "card_label=ViewCam exclusive_caps=1";
        return false;
    }
    pkexec.waitForFinished(120000);

    // modprobe may have succeeded even if persisting failed (e.g. read-only
    // /etc) — the module being present is what matters for this session.
    if (isModuleLoaded()) {
        if (pkexec.exitCode() != 0)
            VC_WARN("v4l2loopback loaded but boot config not written");
        VC_INFO("v4l2loopback module loaded successfully");
        return true;
    }

    auto err = QString(pkexec.readAllStandardError()).trimmed();
    VC_ERROR("Failed to load v4l2loopback (pkexec exit {}): {}",
             pkexec.exitCode(),
             err.isEmpty() ? "user cancelled or permission denied" : err.toStdString());
    // pkexec exits 127 when no polkit authentication agent is running —
    // common on Hyprland/Sway/i3 where the agent isn't autostarted or has
    // crashed. No password dialog can appear, so tell the user why.
    if (pkexec.exitCode() == 127 || err.contains("authentication agent"))
        m_lastError = "No password prompt available (polkit agent not "
                      "running). Run: sudo modprobe v4l2loopback "
                      "card_label=ViewCam exclusive_caps=1";
    else
        m_lastError = "Permission to load v4l2loopback was denied";
    return false;
}

bool V4L2LoopbackWriter::detectDevice(std::string &path) {
    for (int i = 0; i < 64; ++i) {
        std::string devPath = "/dev/video" + std::to_string(i);

        if (!std::filesystem::exists(devPath))
            continue;

        int fd = ::open(devPath.c_str(), O_WRONLY);
        if (fd < 0)
            continue;

        struct v4l2_capability cap {};
        if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
            if (cap.capabilities & V4L2_CAP_VIDEO_OUTPUT) {
                ::close(fd);
                path = devPath;
                VC_INFO("Auto-detected v4l2loopback device: {} ({})",
                        devPath, reinterpret_cast<const char *>(cap.card));
                return true;
            }
        }

        ::close(fd);
    }

    return false;
}

bool V4L2LoopbackWriter::setFormat(int width, int height) {
    struct v4l2_format fmt {};
    fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    fmt.fmt.pix.width = static_cast<unsigned>(width);
    fmt.fmt.pix.height = static_cast<unsigned>(height);
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    fmt.fmt.pix.sizeimage = static_cast<unsigned>(width * height * 2);

    if (ioctl(m_fd, VIDIOC_S_FMT, &fmt) < 0) {
        if (errno == EBUSY) {
            // format is locked, read back what the consumer set
            struct v4l2_format current {};
            current.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            if (ioctl(m_fd, VIDIOC_G_FMT, &current) == 0) {
                if (!adoptDriverFormat(current))
                    return false;
                if (m_width == width && m_height == height) {
                    VC_INFO("Virtual camera format already set: {}x{} (locked by consumer)", m_width, m_height);
                } else {
                    VC_WARN("Virtual camera locked at {}x{}, requested {}x{} - will scale",
                            m_width, m_height, width, height);
                }
                return true;
            }
            VC_ERROR("VIDIOC_S_FMT busy and VIDIOC_G_FMT failed: {}", strerror(errno));
        } else {
            VC_ERROR("VIDIOC_S_FMT failed: {}", strerror(errno));
        }
        return false;
    }

    // VIDIOC_S_FMT is allowed to ADJUST width/height/sizeimage to what the
    // driver supports — trusting the requested values desynced our buffer from
    // the driver's real frame size and corrupted every frame on such drivers.
    if (!adoptDriverFormat(fmt))
        return false;
    VC_INFO("Virtual camera format set: {}x{} YUYV", m_width, m_height);
    return true;
}

/**
 * Take the driver's post-ioctl format as the source of truth: validate the
 * fourcc (a consumer may have locked something we can't produce), and size the
 * write buffer from the driver's sizeimage, never from the requested WxH.
 */
bool V4L2LoopbackWriter::adoptDriverFormat(const struct v4l2_format &fmt) {
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV) {
        VC_ERROR("Virtual camera format is not YUYV (fourcc 0x{:08x}) — cannot feed it; disabling",
                 fmt.fmt.pix.pixelformat);
        return false;
    }
    const int w = static_cast<int>(fmt.fmt.pix.width);
    const int h = static_cast<int>(fmt.fmt.pix.height);
    if (w <= 0 || h <= 0) {
        VC_ERROR("Virtual camera reported invalid format {}x{}", w, h);
        return false;
    }
    m_width = w;
    m_height = h;
    m_formatSet = true;
    const size_t tight = static_cast<size_t>(w) * static_cast<size_t>(h) * 2;
    const size_t size = std::max(static_cast<size_t>(fmt.fmt.pix.sizeimage), tight);
    m_yuyvBuffer.assign(size, 0); // zero-filled: any padding tail stays neutral
    if (size != tight)
        VC_WARN("Driver sizeimage {} != packed YUYV {} — writing zero-padded frames", size, tight);
    return true;
}

void V4L2LoopbackWriter::convertRgbToYuyv(const uchar *rgb, int width, int height) {
    uint8_t *out = m_yuyvBuffer.data();
    int totalPixels = width * height;

    // i+1 guard: a consumer-locked ODD width makes totalPixels odd, and the
    // pair-wise read (idx+3..5) would run 3 bytes past the RGB buffer on the
    // final pixel. The dropped last pixel stays zero (buffer is pre-zeroed).
    for (int i = 0; i + 1 < totalPixels; i += 2) {
        int idx = i * 3;
        int r0 = rgb[idx];
        int g0 = rgb[idx + 1];
        int b0 = rgb[idx + 2];
        int r1 = rgb[idx + 3];
        int g1 = rgb[idx + 4];
        int b1 = rgb[idx + 5];

        // BT.601 conversion
        int y0 = ((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8) + 16;
        int y1 = ((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8) + 16;
        int u  = ((-38 * r0 - 74 * g0 + 112 * b0 + 128) >> 8) + 128;
        int v  = ((112 * r0 - 94 * g0 - 18 * b0 + 128) >> 8) + 128;

        int outIdx = i * 2;
        out[outIdx]     = static_cast<uint8_t>(y0);
        out[outIdx + 1] = static_cast<uint8_t>(u);
        out[outIdx + 2] = static_cast<uint8_t>(y1);
        out[outIdx + 3] = static_cast<uint8_t>(v);
    }
}

static void drawFrameWatermark(QImage &img) {
    const QString text = "ViewCam";
    // Scale the watermark to the frame so it stays consistently visible on the
    // free tier at any resolution — a fixed 14px pill was nearly invisible at
    // 720p/1080p and applied no upgrade pressure. ~1/22 of frame height,
    // clamped so it's neither tiny nor obnoxious.
    const int fontPx = qBound(15, img.height() / 22, 40);
    const int margin = qMax(10, img.height() / 40);

    QFont font;
    font.setPixelSize(fontPx);
    font.setWeight(QFont::DemiBold);

    QFontMetrics fm(font);
    const int padX = fontPx * 2 / 3;
    const int padY = fontPx / 3;
    int tw = fm.horizontalAdvance(text);
    int rh = fm.height() + padY * 2;
    int rw = tw + padX * 2;
    int rx = img.width() - rw - margin;
    int ry = margin;

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 115));
    p.drawRoundedRect(rx, ry, rw, rh, rh / 2, rh / 2);
    p.setFont(font);
    p.setPen(QColor(255, 255, 255, 215));
    p.drawText(rx + padX, ry + padY + fm.ascent(), text);
}

void V4L2LoopbackWriter::writeFrame(const QImage &image) {
    if (m_fd < 0)
        return;

    if (image.isNull())
        return;

    // Stay in RGB32 (BGRA): it's the decoder's native output (zero-conversion
    // in the common case), QPainter's fastest raster format for the watermark
    // and letterbox, and feeds the SIMD BGRA→YUYV pass directly. The old path
    // detoured through RGB888 (an extra full-frame conversion) just to feed a
    // scalar per-pixel YUYV loop.
    QImage rgb = image.format() == QImage::Format_RGB32
        ? image
        : image.convertToFormat(QImage::Format_RGB32);

    int w = rgb.width();
    int h = rgb.height();

    // YUYV needs even width
    if (w % 2 != 0) {
        rgb = rgb.copy(0, 0, w - 1, h);
        w = rgb.width();
    }

    // The output canvas is ALWAYS landscape 16:9, independent of the phone's
    // orientation. Webcam consumers (Discord, Meet, Zoom) lay out a landscape
    // tile and lock the device format on first open; a portrait phone frame
    // used to become a portrait v4l2 format, and every later landscape frame
    // was then letterboxed into a tall "column". Negotiate once and keep the
    // format stable; frames are composited into it below.
    if (!m_formatSet ||
        (m_disabled && (w != m_requestedWidth || h != m_requestedHeight))) {
        m_requestedWidth = w;
        m_requestedHeight = h;
        const int cw = std::max(w, h) >= 1600 ? 1920 : 1280;
        const int ch = cw * 9 / 16;
        // A new source size is a fresh chance after a failed negotiation (e.g.
        // a consumer briefly held a non-YUYV lock) — don't blank the vcam for
        // the whole session.
        if (!setFormat(cw, ch)) {
            m_disabled = true;
            VC_ERROR("Virtual camera format setup failed; retrying on next size change");
            return;
        }
        m_disabled = false;
    } else if (m_disabled) {
        return;
    }

    if (w != m_width || h != m_height) {
        // Fit the frame inside the canvas. A landscape frame fills it; a
        // portrait one is centred over a blurred, darkened copy of itself
        // (instead of black bars) so the tile reads as a normal landscape
        // video rather than a thin column.
        double scale = std::min(static_cast<double>(m_width) / w,
                                static_cast<double>(m_height) / h);
        int fitW = static_cast<int>(w * scale) & ~1;
        int fitH = static_cast<int>(h * scale);
        fitW = std::max(2, fitW);
        fitH = std::max(2, fitH);

        QImage canvas(m_width, m_height, QImage::Format_RGB32);
        QPainter p(&canvas);
        if (fitW < m_width - 1 || fitH < m_height - 1) {
            // Cheap blur: shrink hard, then stretch back up with smoothing.
            QImage tiny = rgb.scaled(std::max(2, m_width / 48), std::max(2, m_height / 48),
                                     Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            QImage bg = tiny.scaled(m_width, m_height, Qt::KeepAspectRatioByExpanding,
                                    Qt::SmoothTransformation);
            p.drawImage((m_width - bg.width()) / 2, (m_height - bg.height()) / 2, bg);
            p.fillRect(canvas.rect(), QColor(0, 0, 0, 110));
        } else {
            canvas.fill(Qt::black);
        }
        p.drawImage((m_width - fitW) / 2, (m_height - fitH) / 2,
                    rgb.scaled(fitW, fitH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        p.end();

        rgb = canvas;
        w = m_width;
        h = m_height;
    }

    // Burn watermark into the frame before virtual camera output.
    if (m_watermarkEnabled)
        drawFrameWatermark(rgb);

#ifdef VIEWCAM_HAVE_FFMPEG
    // One SIMD pass, stride-aware (no compact copy needed). BT.601 limited
    // range — same convention as the old scalar loop; YUYV consumers expect it.
    m_sws = sws_getCachedContext(
        m_sws, w, h, AV_PIX_FMT_BGRA,
        w, h, AV_PIX_FMT_YUYV422, SWS_POINT, nullptr, nullptr, nullptr);
    if (m_sws) {
        const uint8_t *src[4] = { rgb.constBits(), nullptr, nullptr, nullptr };
        const int srcStride[4] = { static_cast<int>(rgb.bytesPerLine()), 0, 0, 0 };
        uint8_t *dst[4] = { m_yuyvBuffer.data(), nullptr, nullptr, nullptr };
        const int dstStride[4] = { w * 2, 0, 0, 0 };
        sws_scale(m_sws, src, srcStride, 0, h, dst, dstStride);
    }
#else
    // Scalar fallback (no FFmpeg): needs tightly-packed RGB888.
    QImage packed = rgb.convertToFormat(QImage::Format_RGB888);
    if (packed.bytesPerLine() == w * 3) {
        convertRgbToYuyv(packed.constBits(), w, h);
    } else {
        std::vector<uint8_t> compact(static_cast<size_t>(w * h * 3));
        for (int y = 0; y < h; ++y) {
            std::memcpy(compact.data() + y * w * 3, packed.constScanLine(y), static_cast<size_t>(w * 3));
        }
        convertRgbToYuyv(compact.data(), w, h);
    }
#endif

    ssize_t written = ::write(m_fd, m_yuyvBuffer.data(), m_yuyvBuffer.size());
    if (written < 0) {
        VC_ERROR("Failed to write frame to virtual camera: {}", strerror(errno));
    } else if (static_cast<size_t>(written) != m_yuyvBuffer.size()) {
        VC_WARN("Short write to virtual camera: {} of {} bytes",
                written, m_yuyvBuffer.size());
    } else if (!m_announced) {
        m_announced = true;
        announceToPipeWire();
    }
}

// With exclusive_caps=1 the device only reports CAPTURE once a writer is
// streaming. PipeWire (WirePlumber's v4l2 monitor) probes a device exactly
// once, when udev announces it — at boot, before any writer — so it decides
// "not a camera" and never creates a source node. Browsers that use the
// PipeWire camera path (Chromium/Brave ≥ ~M140) then never list ViewCam,
// even while frames flow. A synthetic udev remove+add after the first frame
// makes the monitor re-probe and see CAPTURE. (A "change" event does not
// trigger a re-probe — verified.) The uevent file is root-only by default;
// the udev rule installed by ensureModuleLoaded() grants the video group.
// Best-effort: failure only costs PipeWire visibility, never the stream.
void V4L2LoopbackWriter::announceToPipeWire() {
    const std::string node =
        std::filesystem::path(m_devicePath).filename().string();
    const std::string uevent = "/sys/class/video4linux/" + node + "/uevent";

    int fd = ::open(uevent.c_str(), O_WRONLY);
    if (fd < 0) {
        VC_DEBUG("Cannot re-announce {} to PipeWire: {}", node, strerror(errno));
        return;
    }
    bool ok = ::write(fd, "remove", 6) == 6;
    ::close(fd);
    // Give udev a moment so the monitor sees remove and add as two events.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    fd = ::open(uevent.c_str(), O_WRONLY);
    if (fd >= 0) {
        ok = ::write(fd, "add", 3) == 3 && ok;
        ::close(fd);
    }
    if (ok)
        VC_INFO("Re-announced {} so PipeWire exposes it as a camera", node);
    else
        VC_WARN("Failed to re-announce {} to PipeWire", node);
}
