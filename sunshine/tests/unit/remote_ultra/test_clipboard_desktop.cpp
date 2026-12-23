/**
 * @file tests/unit/remote_ultra/test_clipboard_desktop.cpp
 * @brief Test what src/remote_ultra/clipboard_desktop.cpp shares, without touching any clipboard.
 */
// test includes
#include "../../tests_common.h"

#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // standard includes
  #include <cstdlib>
  #include <string>

  // lib includes
  #include <QBuffer>
  #include <QColorSpace>
  #include <QImage>
  #include <QMimeData>
  #include <QUrl>

  // local includes
  #include <src/remote_ultra/clipboard_desktop.h>

using namespace remote_ultra::clipboard;

namespace {
  /**
   * @brief Create a small image.
   * @return Image with a recognizable pixel.
   */
  QImage small_image() {
    QImage image {2, 1, QImage::Format_RGB32};
    image.fill(Qt::red);
    image.setPixelColor(1, 0, Qt::blue);
    return image;
  }
}  // namespace

TEST(ClipboardDesktopTest, TextIsCapturedAsUtf8) {
  QMimeData mime;
  mime.setText(QStringLiteral("h\u00e9llo"));
  const auto encode = capture(mime);
  ASSERT_TRUE(encode);
  const auto content = encode();
  EXPECT_EQ(content.type, text_type);
  EXPECT_EQ(content.body, "h\u00e9llo");
}

TEST(ClipboardDesktopTest, ImageIsCapturedAsPng) {
  QMimeData mime;
  mime.setImageData(small_image());
  const auto encode = capture(mime);
  ASSERT_TRUE(encode);
  const auto content = encode();
  EXPECT_EQ(content.type, png_type);
  EXPECT_EQ(QImage::fromData(QByteArray::fromStdString(content.body), "PNG").pixelColor(1, 0), QColor {Qt::blue});
}

TEST(ClipboardDesktopTest, TextWinsOverImage) {
  QMimeData mime;
  mime.setImageData(small_image());
  mime.setText("text");
  const auto encode = capture(mime);
  ASSERT_TRUE(encode);
  EXPECT_EQ(encode().type, text_type);
}

TEST(ClipboardDesktopTest, OversizeTextIsNotCaptured) {
  QMimeData mime;
  mime.setText(QString {static_cast<qsizetype>(max_body_size + 1), QLatin1Char {'a'}});
  EXPECT_FALSE(capture(mime));
}

TEST(ClipboardDesktopTest, FilesAreNotCaptured) {
  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile("/tmp/file")});
  mime.setText("/tmp/file");
  EXPECT_FALSE(capture(mime));
}

TEST(ClipboardDesktopTest, HtmlAloneIsNotCaptured) {
  QMimeData mime;
  mime.setHtml("<b>text</b>");
  EXPECT_FALSE(capture(mime));
}

TEST(ClipboardDesktopTest, PasswordManagerHintIsNotCaptured) {
  QMimeData mime;
  mime.setText("password");
  mime.setData("x-kde-passwordManagerHint", "secret");
  EXPECT_FALSE(capture(mime));
}

TEST(ClipboardDesktopTest, UnreadableHintCountsAsPassword) {
  QMimeData mime;
  mime.setText("password");
  mime.setData(password_hint, "");
  EXPECT_FALSE(capture(mime));
}

TEST(ClipboardDesktopTest, ComposedTextIsMarkedAsOurs) {
  const auto mime = compose({text_type, "h\u00e9llo"});
  ASSERT_TRUE(mime);
  EXPECT_EQ(mime->text(), QStringLiteral("h\u00e9llo"));
  EXPECT_FALSE(capture(*mime));
}

TEST(ClipboardDesktopTest, ComposedImageIsMarkedAsOurs) {
  QBuffer png;
  ASSERT_TRUE(small_image().save(&png, "PNG"));
  const auto mime = compose({png_type, png.data().toStdString()});
  ASSERT_TRUE(mime);
  EXPECT_EQ(qvariant_cast<QImage>(mime->imageData()).size(), QSize(2, 1));
  EXPECT_FALSE(capture(*mime));
}

TEST(ClipboardDesktopTest, ComposedImageHasNoColorProfileOrText) {
  auto image = small_image();
  image.setColorSpace(QColorSpace::AdobeRgb);
  image.setText("Comment", "from the client");
  QBuffer png;
  ASSERT_TRUE(image.save(&png, "PNG"));
  const auto mime = compose({png_type, png.data().toStdString()});
  ASSERT_TRUE(mime);
  const auto composed = qvariant_cast<QImage>(mime->imageData());
  EXPECT_FALSE(composed.colorSpace().isValid());
  EXPECT_TRUE(composed.textKeys().isEmpty());
}

TEST(ClipboardDesktopTest, UndecodableImageIsNotComposed) {
  EXPECT_FALSE(compose({png_type, "\x89PNG"}));
}

/**
 * @brief Runs its tests in a new process. Not a BaseTest: that one captures the output, which death tests do as well.
 */
class ClipboardDesktopProcessTest: public testing::Test {
protected:
  void SetUp() override {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
  }

  void TearDown() override {
    GTEST_FLAG_SET(death_test_style, saved_style_);
  }

private:
  std::string saved_style_ = GTEST_FLAG_GET(death_test_style);
};

TEST_F(ClipboardDesktopProcessTest, WriteWithoutADesktopIsRefused) {
  // Other tests create a Qt application in this process.
  EXPECT_EXIT(std::_Exit(desktop_write({text_type, "text"}) ? 1 : 0), testing::ExitedWithCode(0), "");
}
#endif
