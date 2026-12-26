#include "api/ProxyArchive.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QtEndian>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>

namespace proxy_archive {
    namespace {
        constexpr qint64 kMaxArchive = 128 * 1024 * 1024;
        constexpr qint64 kMaxExpanded = 192 * 1024 * 1024;
        constexpr int kMaxEntries = 32;

        quint32 le32(const char* p) { return qFromLittleEndian<quint32>(p); }
        quint16 le16(const char* p) { return qFromLittleEndian<quint16>(p); }

        // A single gzip stream (tar), raw deflate stream (ZIP), or stored ZIP member.
        // Never allocate using a size supplied by the archive.
        class Reader final {
        public:
            Reader(QByteArrayView input, int windowBits)
                : m_stored(windowBits == 0) {
                m_zip.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
                m_zip.avail_in = static_cast<uInt>(input.size());
                if (!m_stored)
                    m_status = inflateInit2(&m_zip, windowBits);
            }
            ~Reader() {
                if (!m_stored)
                    inflateEnd(&m_zip);
            }
            Reader(const Reader&) = delete;
            Reader& operator=(const Reader&) = delete;

            bool read(char* out, uInt size) {
                if (m_stored) {
                    if (size > m_zip.avail_in)
                        return false;
                    std::memcpy(out, m_zip.next_in, size);
                    m_zip.next_in += size;
                    m_zip.avail_in -= size;
                    return true;
                }
                m_zip.next_out = reinterpret_cast<Bytef*>(out);
                m_zip.avail_out = size;
                while (m_zip.avail_out && m_status == Z_OK) m_status = inflate(&m_zip, Z_NO_FLUSH);
                return m_zip.avail_out == 0 && (m_status == Z_OK || m_status == Z_STREAM_END);
            }

            bool finished() {
                if (m_stored)
                    return m_zip.avail_in == 0;
                char extra;
                return !read(&extra, 1) && m_status == Z_STREAM_END && m_zip.avail_in == 0;
            }

        private:
            z_stream m_zip{};
            bool m_stored;
            int m_status = Z_OK;
        };

        struct Payload {
            QByteArray prefix;
            QByteArray executable;
            QTemporaryFile binary;
            QTemporaryFile license;
            QCryptographicHash hash{QCryptographicHash::Sha256};

            bool
            member(Reader& reader, QByteArrayView path, qint64 size, bool directory, const quint32* crc = nullptr) {
                if (!path.startsWith(prefix))
                    return false;
                const auto name = path.sliced(prefix.size());
                if (directory)
                    return name.isEmpty() && size == 0;
                if (name.isEmpty() || name == "." || name == ".." || name.contains('/') || name.contains('\\') ||
                    name.contains('\0') || name.contains(':'))
                    return false;

                QTemporaryFile* file = nullptr;
                if (name == executable)
                    file = &binary;
                else if (name == "LICENSE") {
                    if (size > 64 * 1024)
                        return false;
                    file = &license;
                }
                if (file && (size == 0 || file->isOpen() || !file->open()))
                    return false;

                std::array<char, 65536> buffer;
                uLong checksum = 0;
                while (size > 0) {
                    const auto n = static_cast<uInt>(std::min<qint64>(size, buffer.size()));
                    if (!reader.read(buffer.data(), n))
                        return false;
                    if (crc)
                        checksum = crc32(checksum, reinterpret_cast<const Bytef*>(buffer.data()), n);
                    if (file && file->write(buffer.data(), n) != n)
                        return false;
                    if (file == &binary)
                        hash.addData(QByteArrayView(buffer.data(), n));
                    size -= n;
                }
                return !crc || checksum == *crc;
            }
        };

        qint64 octal(QByteArrayView field) {
            qint64 value = 0;
            const auto [end, error] = std::from_chars(field.begin(), field.end(), value, 8);
            if (error != std::errc{} || value < 0 ||
                !std::all_of(end, field.end(), [](char c) { return c == 0 || c == ' '; }))
                return -1;
            return value;
        }

        bool unpackTar(QByteArrayView data, Payload& out) {
            if (data.size() < 18)
                return false;
            qint64 remaining = le32(data.end() - 4); // gzip ISIZE
            if (remaining > kMaxExpanded || remaining % 512)
                return false;
            Reader reader(data, MAX_WBITS + 16);
            std::array<char, 512> block;
            int entries = 0;
            int zeros = 0;
            while (remaining > 0) {
                if (!reader.read(block.data(), block.size()))
                    return false;
                remaining -= 512;
                const QByteArrayView header(block.data(), block.size());
                if (std::all_of(header.begin(), header.end(), [](char c) { return c == 0; })) {
                    ++zeros;
                    continue;
                }
                if (zeros || ++entries > kMaxEntries || header.sliced(257, 5) != "ustar" || header[345] != 0)
                    return false;
                const qint64 checksum = octal(header.sliced(148, 8));
                std::fill_n(block.begin() + 148, 8, ' ');
                qint64 sum = 0;
                for (unsigned char c : block) sum += c;
                if (sum != checksum)
                    return false;
                const auto size = octal(header.sliced(124, 12));
                const auto type = header[156];
                if (size < 0 || size > remaining || (type != '0' && type != 0 && type != '5'))
                    return false;
                auto path = header.first(100);
                if (const auto end = path.indexOf('\0'); end >= 0)
                    path = path.first(end);
                if (!out.member(reader, path, size, type == '5'))
                    return false;
                const auto padding = static_cast<uInt>((512 - size % 512) % 512);
                if (padding && !reader.read(block.data(), padding))
                    return false;
                remaining -= size + padding;
            }
            return zeros >= 2 && reader.finished();
        }

        // Release ZIPs use a single disk and 32-bit sizes. Read the central directory
        // directly, never pass names from it to a filesystem API.
        bool unpackZip(QByteArrayView data, Payload& out) {
            if (data.size() < 22)
                return false;
            const char* end = data.end() - 22;
            const int count = le16(end + 10);
            const qint64 directory = le32(end + 16);
            if (le32(end) != 0x06054b50 || le32(end + 4) || le16(end + 8) != count || count > kMaxEntries ||
                le16(end + 20) || directory + le32(end + 12) != data.size() - 22)
                return false;
            qint64 cursor = directory;
            qint64 expanded = 0;
            for (int i = 0; i < count; ++i) {
                if (cursor + 46 > data.size() - 22)
                    return false;
                const auto* entry = data.data() + cursor;
                const auto flags = le16(entry + 8);
                const auto method = le16(entry + 10);
                const auto crc = le32(entry + 16);
                const qint64 compressed = le32(entry + 20);
                const qint64 size = le32(entry + 24);
                const auto length = le16(entry + 28);
                const auto type = (le32(entry + 38) >> 16) & 0170000;
                const qint64 offset = le32(entry + 42);
                cursor += 46 + length + le16(entry + 30) + le16(entry + 32);
                expanded += size;
                if (le32(entry) != 0x02014b50 || flags & ~0x080e || (method != 0 && method != 8) ||
                    cursor > data.size() - 22 || offset + 30 > directory || expanded > kMaxExpanded ||
                    (type && type != 0100000 && type != 0040000))
                    return false;
                const auto* local = data.data() + offset;
                const auto start = offset + 30 + length + le16(local + 28);
                const QByteArrayView path(entry + 46, length);
                if (le32(local) != 0x04034b50 || le16(local + 6) != flags || le16(local + 8) != method ||
                    le16(local + 26) != length || start + compressed > directory ||
                    QByteArrayView(local + 30, length) != path)
                    return false;
                Reader reader(data.sliced(start, compressed), method == 8 ? -MAX_WBITS : 0);
                if (!out.member(reader, path, size, type == 0040000 || path.endsWith('/'), &crc) || !reader.finished())
                    return false;
            }
            return cursor == data.size() - 22;
        }
    } // namespace

    bool extract(const QString& archivePath,
                 const QString& filename,
                 const QString& installDir,
                 const QByteArray& executableSha256) {
        const bool zip = filename.endsWith("-windows-amd64.zip");
        if ((!zip && !filename.endsWith("-linux-amd64.tar.gz") && !filename.endsWith("-darwin-arm64.tar.gz")) ||
            !filename.startsWith("sing-box-") || filename.contains('/') || filename.contains('\\') ||
            filename.contains(QChar::Null) || executableSha256.size() != 64)
            return false;
        const QDir dir(installDir);
        const QFileInfo target(installDir);
        if (!target.isDir() || target.isSymLink() ||
            !dir.isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
            return false;
        QFile file(archivePath);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const auto size = file.size();
        if (size <= 0 || size > kMaxArchive)
            return false;
        const auto* mapped = file.map(0, size);
        if (!mapped)
            return false;
        const QByteArrayView data(reinterpret_cast<const char*>(mapped), size);
        Payload out{filename.chopped(zip ? 4 : 7).toUtf8() + '/',
                    zip ? "sing-box.exe" : "sing-box",
                    QTemporaryFile(dir.filePath(".binary-XXXXXX")),
                    QTemporaryFile(dir.filePath(".license-XXXXXX"))};
        if (!(zip ? unpackZip(data, out) : unpackTar(data, out)) || !out.binary.isOpen() || !out.license.isOpen() ||
            out.hash.result().toHex() != executableSha256 || !out.binary.flush() || !out.license.flush())
            return false;
#ifndef Q_OS_WIN
        if (!out.binary.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
            return false;
#endif
        if (!out.license.rename(dir.filePath("LICENSE")) ||
            !out.binary.rename(dir.filePath(QString::fromLatin1(out.executable))))
            return false;
        out.binary.setAutoRemove(false);
        out.license.setAutoRemove(false);
        return true;
    }
} // namespace proxy_archive
