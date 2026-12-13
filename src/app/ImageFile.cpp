#include "app/ImageFile.h"

#include "app/DocumentTools.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QFileInfo>
#include <QImageReader>
#include <QStringList>

#include <stdexcept>

namespace pagiseal::app {

namespace {

constexpr int kLargestSide = 2400;          // A4 の紙幅いっぱいで約 290 dpi
constexpr qsizetype kLargestFile = 3'000'000;

QString text(const char* s) { return QCoreApplication::translate("ImageFile", s); }

QByteArray encode(const QImage& image, const char* format, int quality)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, format, quality);
    return bytes;
}

QImage read(QImageReader& reader)
{
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    if (image.isNull())
        throw std::runtime_error(text("画像を読めません：%1").arg(reader.errorString()).toStdString());
    return image;
}

// そのまま PDF に入れられる形式か
bool usable(QImageReader& reader, const QByteArray& format)
{
    return reader.transformation() == QImageIOHandler::TransformationNone && (format == "jpeg" || format == "jpg" || format == "png");
}

} // namespace

QByteArray loadImage(const QString& path, QSize* size)
{
    QImageReader reader(path);
    const QByteArray format = reader.format();
    const bool asIs = usable(reader, format);
    const QImage image = read(reader);
    *size = image.size();
    return asIs ? readFile(path) : encode(image, "PNG", -1);
}

QByteArray pictureBytes(const QImage& given, QSize* size)
{
    QImage image = given;
    if (std::max(image.width(), image.height()) > kLargestSide)
        image = image.scaled(kLargestSide, kLargestSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    *size = image.size();
    const QByteArray png = encode(image, "PNG", -1);
    return image.hasAlphaChannel() || png.size() < 400'000 ? png : encode(image, "JPEG", 90); // 写真は JPEG のほうが小さい
}

QByteArray loadPicture(const QString& path, QSize* size)
{
    QImageReader reader(path);
    const QByteArray format = reader.format();
    const bool asIs = usable(reader, format);
    const QImage image = read(reader);
    if (asIs && std::max(image.width(), image.height()) <= kLargestSide && QFileInfo(path).size() <= kLargestFile) {
        *size = image.size();
        return readFile(path);
    }
    return pictureBytes(image, size);
}

bool isImageFile(const QString& path)
{
    const QByteArray ending = QFileInfo(path).suffix().toLower().toLatin1();
    return ending != "pdf" && !ending.isEmpty() && QImageReader::supportedImageFormats().contains(ending);
}

QString imageFilter()
{
    QStringList all;
    for (const QByteArray& f : QImageReader::supportedImageFormats())
        if (f != "pdf")
            all << "*." + QString::fromLatin1(f);
    return text("画像") + " (" + all.join(u' ') + ')';
}

} // namespace pagiseal::app
