#include <Arduino.h>
#include <Adafruit_Protomatter.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <LittleFS.h>
#include <algorithm>
#include <vector>

// =-------------------------------------------------------------------------------= Signatures =--=

uint16_t dimmed_color(uint8_t red, uint8_t green, uint8_t blue);


// =----------------------------------------------------------------------------= Configuration =--=

constexpr uint16_t kMatrixWidth = 128;               // Total width of horizontal chained displays
constexpr uint16_t kMatrixHeight = 32;
constexpr uint8_t kBitDepth = 5;                     // 6-bit bitplanes for best color range
constexpr uint8_t kDisplayBrightnessPercent = 50;    // 0-100; cap current draw for USB power
constexpr uint16_t kFrameIntervalMs = 16;            // Target frame cadence in ms
constexpr float kScrollSpeedPixelsPerSecond = 20.0f; // Horizontal speed
constexpr uint32_t kImageHoldMs = 30000;             // Swap delay when in image mode
constexpr uint32_t kFpsReportIntervalMs = 3000;      // Serial report cadence

// MatrixPortal S3 pin map
uint8_t rgbPins[] = {42, 41, 40, 38, 39, 37};
uint8_t addrPins[] = {45, 36, 48, 35};
constexpr uint8_t clockPin = 2;
constexpr uint8_t latchPin = 47;
constexpr uint8_t oePin = 14;
constexpr uint8_t addrCount = sizeof(addrPins) / sizeof(addrPins[0]);

Adafruit_Protomatter matrix(
  kMatrixWidth, kBitDepth, 1, rgbPins, addrCount,
  addrPins, clockPin, latchPin, oePin,
  true /* double buffer for smooth scrolls */
);

constexpr char kMessage[] = "Voltz Makes";

uint32_t lastFrameMillis = 0;          // Tracks when the last animation frame ran
uint32_t scrollStartMillis = 0;        // Timestamp anchor for time-based scrolling
int16_t baselineY = kMatrixHeight / 2; // Updated once font metrics known
int16_t messageWidth = 0;              // Cached message width in pixels
int16_t scrollRange = kMatrixWidth;    // Distance before wrapping
GFXcanvas16 imageCanvas(kMatrixWidth, kMatrixHeight);
bool imageFramePending = true;      // Triggers pushing canvas to the matrix

uint32_t fpsWindowStartMillis = 0;  // Start timestamp for FPS window
uint32_t fpsFrameAccumulator = 0;   // Frames counted inside current window

std::vector<String> imagePaths;
size_t currentImageIndex = 0;
uint32_t lastImageSwapMillis = 0;
bool imageBufferValid = false;

enum class RenderMode : uint8_t {
  Marquee,
  Image,
};

RenderMode activeRenderMode = RenderMode::Image;

enum class BmpPixelEncoding : uint8_t {
  RGB565,
  BGR555,
};

const uint16_t kPrimaryTextColor = dimmed_color(255, 160, 20);
const uint16_t kWarningBgColor = dimmed_color(60, 0, 0);
const uint16_t kWarningTextColor = dimmed_color(255, 255, 0);

namespace {
  uint16_t read_le16(const uint8_t *data) {
    return static_cast<uint16_t>(data[0]) | (static_cast<uint16_t>(data[1]) << 8);
  }

  uint32_t read_le32(const uint8_t *data) {
    return static_cast<uint32_t>(data[0]) |
    (static_cast<uint32_t>(data[1]) << 8) |
    (static_cast<uint32_t>(data[2]) << 16) |
    (static_cast<uint32_t>(data[3]) << 24);
  }
}


// =----------------------------------------------------------------------------------= Helpers =--=

/*
  BMP Handling
*/
bool has_bmp_extension(const String &name) {
  String lower = name;
  lower.toLowerCase();
  return lower.endsWith(".bmp");
}

uint16_t convert_to_rgb565(uint16_t rawPixel, BmpPixelEncoding encoding) {
  if (encoding == BmpPixelEncoding::RGB565) {
    return rawPixel;
  }
  const uint16_t red5 = (rawPixel >> 10) & 0x1F;
  const uint16_t green5 = (rawPixel >> 5) & 0x1F;
  const uint16_t blue5 = rawPixel & 0x1F;
  const uint16_t green6 = static_cast<uint16_t>((green5 << 1) | (green5 >> 4));
  return static_cast<uint16_t>((red5 << 11) | (green6 << 5) | blue5);
}

void collect_bitmap_paths() {
  imagePaths.clear();
  File root = LittleFS.open("/");
  if (!root || !root.isDirectory()) {
    Serial.println("Failed to open LittleFS root");
    return;
  }
  for (File entry = root.openNextFile(); entry; entry = root.openNextFile()) {
    if (!entry.isDirectory()) {
      String filename = entry.name();
      if (!filename.startsWith("/")) {
        filename = "/" + filename;
      }
      if (has_bmp_extension(filename)) {
        imagePaths.push_back(filename);
      }
    }
    entry.close();
  }
  root.close();
  std::sort(imagePaths.begin(), imagePaths.end(), [](const String &a, const String &b) {
    return a.compareTo(b) < 0;
  });
}

/*
  Image Handling
*/
uint16_t apply_brightness(uint16_t color565) {
  if (kDisplayBrightnessPercent >= 100) {
    return color565;
  }
  const uint16_t red5 = (color565 >> 11) & 0x1F;
  const uint16_t green6 = (color565 >> 5) & 0x3F;
  const uint16_t blue5 = color565 & 0x1F;
  const uint16_t scaledRed = static_cast<uint16_t>((red5 * kDisplayBrightnessPercent + 50) / 100);
  const uint16_t scaledGreen = static_cast<uint16_t>((green6 * kDisplayBrightnessPercent + 50) / 100);
  const uint16_t scaledBlue = static_cast<uint16_t>((blue5 * kDisplayBrightnessPercent + 50) / 100);
  return static_cast<uint16_t>((scaledRed << 11) | (scaledGreen << 5) | scaledBlue);
}

uint16_t dimmed_color(uint8_t red, uint8_t green, uint8_t blue) {
  return apply_brightness(matrix.color565(red, green, blue));
}

bool load_active_image() {
  imageFramePending = true;
  if (imagePaths.empty()) {
    imageBufferValid = false;
    return false;
  }

  const String &path = imagePaths[currentImageIndex];
  Serial.print("Loading ");
  Serial.println(path);
  File bmp = LittleFS.open(path, "r");

  if (!bmp) {
    Serial.println("Failed to open BMP");
    imageBufferValid = false;
    return false;
  }

  uint8_t header[54];
  if (bmp.read(header, sizeof(header)) != sizeof(header)) {
    Serial.println("Incomplete BMP header");
    bmp.close();
    imageBufferValid = false;
    return false;
  }

  if (header[0] != 'B' || header[1] != 'M') {
    Serial.println("Not a BMP file");
    bmp.close();
    imageBufferValid = false;
    return false;
  }

  const int32_t bmpWidth = static_cast<int32_t>(read_le32(&header[18]));
  const int32_t rawHeight = static_cast<int32_t>(read_le32(&header[22]));
  const uint16_t bitDepth = read_le16(&header[28]);
  const uint32_t compression = read_le32(&header[30]);
  const uint32_t pixelOffset = read_le32(&header[10]);
  const int32_t bmpHeight = rawHeight >= 0 ? rawHeight : -rawHeight;
  const bool bottomUp = rawHeight > 0;

  if (bmpWidth != kMatrixWidth || bmpHeight != kMatrixHeight) {
    Serial.println("Unexpected BMP dimensions");
    bmp.close();
    imageBufferValid = false;
    return false;
  }

  if (bitDepth != 16 || (compression != 0 && compression != 3)) {
    Serial.println("Only uncompressed 16-bit BMPs are supported");
    bmp.close();
    imageBufferValid = false;
    return false;
  }

  const BmpPixelEncoding pixelEncoding = (compression == 0)
    ? BmpPixelEncoding::BGR555
    : BmpPixelEncoding::RGB565;

  if (!bmp.seek(pixelOffset)) {
    Serial.println("Failed to seek to pixel data");
    bmp.close();
    imageBufferValid = false;
    return false;
  }

  const uint32_t rowStrideBytes = ((bitDepth * bmpWidth + 31) / 32) * 4;
  std::vector<uint8_t> row(rowStrideBytes);
  uint16_t *dest = imageCanvas.getBuffer();

  for (int32_t rowIndex = 0; rowIndex < bmpHeight; ++rowIndex) {
    if (bmp.read(row.data(), rowStrideBytes) != rowStrideBytes) {
      Serial.println("Failed to read BMP row");
      bmp.close();
      imageBufferValid = false;
      return false;
    }

    const int32_t destY = bottomUp ? (bmpHeight - 1 - rowIndex) : rowIndex;
    uint16_t *rowPtr = dest + destY * kMatrixWidth;

    for (int32_t x = 0; x < bmpWidth; ++x) {
      const size_t byteIndex = static_cast<size_t>(x) * 2;
      const uint16_t rawPixel = static_cast<uint16_t>(row[byteIndex]) |
        (static_cast<uint16_t>(row[byteIndex + 1]) << 8);
      const uint16_t rgb565 = convert_to_rgb565(rawPixel, pixelEncoding);
      rowPtr[x] = apply_brightness(rgb565);
    }
  }

  bmp.close();
  imageBufferValid = true;
  lastImageSwapMillis = millis();

  return true;
}

void maybe_cycle_image() {
  if (imagePaths.size() < 2) {
    return;
  }
  const uint32_t now = millis();
  if (now - lastImageSwapMillis < kImageHoldMs) {
    return;
  }
  for (size_t attempt = 0; attempt < imagePaths.size(); ++attempt) {
    currentImageIndex = (currentImageIndex + 1) % imagePaths.size();
    if (load_active_image()) {
      return;
    }
  }
}

/*
  Setup and Animation
*/

[[noreturn]] void stopWithError(ProtomatterStatus status) {
  while (true) {
    Serial.print("Protomatter init failed: ");
    Serial.println(static_cast<int>(status));
    delay(1000);
  }
}

void configure_text_metrics() {
  int16_t x1, y1;
  uint16_t w, h;

  matrix.getTextBounds(kMessage, 0, 0, &x1, &y1, &w, &h);
  messageWidth = static_cast<int16_t>(w);
  scrollRange = kMatrixWidth + messageWidth;

  if (scrollRange < 1) {
    scrollRange = 1;
  }

  baselineY = ((kMatrixHeight - static_cast<int16_t>(h)) / 2) - y1;
}

bool animation_frame_ready() {
  const uint32_t now = millis();
  if (now - lastFrameMillis < kFrameIntervalMs) {
    return false;
  }
  lastFrameMillis = now;
  return true;
}

int16_t current_scroll_position(uint32_t frameTimestamp) {
  if (scrollRange <= 0) {
    return kMatrixWidth;
  }

  const uint32_t elapsed = frameTimestamp - scrollStartMillis;
  const float distance = (elapsed * kScrollSpeedPixelsPerSecond) / 1000.0f;
  const int32_t offset = static_cast<int32_t>(distance) % scrollRange;

  return kMatrixWidth - static_cast<int16_t>(offset);
}

void report_fps_if_due() {
  const uint32_t now = millis();
  if (fpsWindowStartMillis == 0) {
    fpsWindowStartMillis = now;
  }
  fpsFrameAccumulator += matrix.getFrameCount();
  const uint32_t elapsed = now - fpsWindowStartMillis;
  if (elapsed < kFpsReportIntervalMs || fpsFrameAccumulator == 0) {
    return;
  }
  const float fps = (fpsFrameAccumulator * 1000.0f) / static_cast<float>(elapsed);
  Serial.print("FPS: ");
  Serial.println(fps, 2);
  fpsWindowStartMillis = now;
  fpsFrameAccumulator = 0;
}


// =---------------------------------------------------------------------------------= Programs =--=

void render_marquee() {
  const int16_t textX = current_scroll_position(lastFrameMillis);
  matrix.fillScreen(0);
  matrix.setCursor(textX, baselineY);
  matrix.setTextColor(kPrimaryTextColor);
  matrix.print(kMessage);
  matrix.show();
}

void render_image() {
  if (imagePaths.empty()) {
    if (!imageFramePending) {
      return;
    }

    matrix.fillScreen(kWarningBgColor);
    matrix.setCursor(4, baselineY);
    matrix.setTextColor(kWarningTextColor);
    matrix.print("NO BMP");
    matrix.show();
    imageFramePending = false;

    return;
  }

  maybe_cycle_image();

  if (!imageBufferValid) {
    if (!imageFramePending) {
      return;
    }

    matrix.fillScreen(kWarningBgColor);
    matrix.setCursor(4, baselineY);
    matrix.setTextColor(kWarningTextColor);
    matrix.print("IMG ERR");
    matrix.show();
    imageFramePending = false;

    return;
  }

  if (!imageFramePending) {
    return;
  }

  matrix.drawRGBBitmap(0, 0, imageCanvas.getBuffer(), kMatrixWidth, kMatrixHeight);
  matrix.show();
  imageFramePending = false;
}


// =------------------------------------------------------------------------------------= Setup =--=

void setup_serial() {
  Serial.begin(115200);
  while (!Serial && millis() < 2000) {
    delay(10);
  }
  Serial.println("Matrix Portal Starting...");
}

void setup_matrix() {
  ProtomatterStatus status = matrix.begin();

  Serial.print("Protomatter status: ");
  Serial.println(static_cast<int>(status));

  if (status != PROTOMATTER_OK) {
    stopWithError(status);
  }
}

void setup_filesystem() {
  Serial.println("Mounting LittleFS...");
  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS mount failed");
    while (true) {
      delay(1000);
    }
  }

  collect_bitmap_paths();

  if (imagePaths.empty()) {
    Serial.println("No BMP assets found in LittleFS");
    return;
  }

  if (!load_active_image()) {
    Serial.println("Initial image load failed");
  }
}

void setup_text_layout() {
  matrix.setFont(&FreeSansBold12pt7b);
  matrix.setTextSize(1);
  matrix.setTextColor(kPrimaryTextColor);
  matrix.setTextWrap(false);
  configure_text_metrics();
  matrix.fillScreen(0);
  matrix.show();
  scrollStartMillis = millis();
}


// =-------------------------------------------------------------------------------------= Loop =--=

void loop_render() {
  if (!animation_frame_ready()) {
    return;
  }

  switch (activeRenderMode) {
    case RenderMode::Image:
      render_image();
      break;
    case RenderMode::Marquee:
    default:
      render_marquee();
      break;
  }

  report_fps_if_due();
}


// =-------------------------------------------------------------------------------= Main Entry =--=

void setup() {
  setup_serial();
  setup_matrix();
  setup_filesystem();
  setup_text_layout();
}

void loop() {
  loop_render();
}
