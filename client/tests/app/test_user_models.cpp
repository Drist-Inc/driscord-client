#include "api/ApiClient.h"
#include "data/UserDirectory.h"
#include "data/UserModels.h"

#include <QColor>
#include <QFile>
#include <QNetworkAccessManager>
#include <QTemporaryDir>
#include <QTest>

using namespace user_models;

class TestUserModels : public QObject {
    Q_OBJECT

private slots:
    void serverTagMetadataDoesNotNeedTheTaggedServerInTheDirectory() {
        handlers::User user{.username = {"alice"}};
        user.server_tag = driscord::api::Nullable<handlers::UserServerTag>{
            handlers::UserServerTag{.server_id = handlers::ServerId{99},
                                    .server_name = "A private server",
                                    .text = "AbC12",
                                    .icon = "shield",
                                    .color = "#123ABC"}};
        const auto shown = userToVariant(user, QStringLiteral("https://api.test"));
        QCOMPARE(shown.value("serverTagServerId").toInt(), 99);
        QCOMPARE(shown.value("serverTag").toString(), QStringLiteral("AbC12"));
        QCOMPARE(shown.value("serverTagIcon").toString(), QStringLiteral("shield"));
        QCOMPARE(shown.value("serverTagColor").toString(), QStringLiteral("#123ABC"));
        QCOMPARE(shown.value("serverTagServerName").toString(), QStringLiteral("A private server"));

        user.server_tag = driscord::api::Nullable<handlers::UserServerTag>{};
        const auto cleared = userToVariant(user, {});
        QCOMPARE(cleared.value("serverTagServerId").toInt(), 0);
        QVERIFY(cleared.value("serverTag").toString().isEmpty());
        QVERIFY(cleared.value("serverTagIcon").toString().isEmpty());
        QVERIFY(cleared.value("serverTagColor").toString().isEmpty());
        QVERIFY(cleared.value("serverTagServerName").toString().isEmpty());
    }

    void avatarCropIsASquareFilledAroundTheImage() {
        QImage source(100, 50, QImage::Format_RGB32);
        source.fill(Qt::red);

        const QImage crop = renderAvatarCrop(source, 1.0, 0, 0);
        QCOMPARE(crop.size(), QSize(256, 256));
        QCOMPARE(QColor(crop.pixel(128, 128)), QColor(Qt::red));
        QCOMPARE(QColor(crop.pixel(2, 2)), QColor(0x1e, 0x1f, 0x22));

        const QImage shifted = renderAvatarCrop(source, 1.0, -128, 0);
        QCOMPARE(QColor(shifted.pixel(128, 128)), QColor(0x1e, 0x1f, 0x22));

        source.setDevicePixelRatio(1.5);
        QCOMPARE(renderAvatarCrop(source, 1.0, 0, 0), crop);
    }

    void anAnimatedAvatarRidesInThePictureUrl() {
        handlers::User user{.username = {"alice"}, .display_name = {}, .avatar_url = std::string("/users/7/avatar/aa")};
        const QString api = QStringLiteral("https://api.test");
        QCOMPARE(avatarUrl(api, user), QStringLiteral("https://api.test/users/7/avatar/aa"));

        user.avatar_animation =
            handlers::AvatarAnimation{.url = "/users/7/avatar-animation/bb", .frames = 24, .fps = 12};
        QCOMPARE(avatarUrl(api, user),
                 QStringLiteral("https://api.test/users/7/avatar/aa#reel=24,12,"
                                "https://api.test/users/7/avatar-animation/bb"));
        QCOMPARE(userToVariant(user, api).value("avatarUrl").toString(), avatarUrl(api, user));

        // An animation is nothing without its picture.
        user.avatar_url = {};
        QCOMPARE(avatarUrl(api, user), QString());
    }

    void liveUserCacheProfileOverridesAnOlderRestoredProfileInProjections() {
        QNetworkAccessManager network;
        ApiClient api(&network);
        UserDirectory directory(&api, QStringLiteral("https://api.test"));

        handlers::User restored{.id = handlers::UserId{7},
                                .username = {"alice"},
                                .display_name = std::string("Restored Alice"),
                                .avatar_url = std::string("/users/7/avatar/old"),
                                .version = 99};
        QVERIFY(directory.cache().restore(restored));

        handlers::User live{.id = handlers::UserId{7},
                            .username = {"alice"},
                            .display_name = std::string("Live Alice"),
                            .avatar_url = std::string("/users/7/avatar/live"),
                            .version = 1};
        QVERIFY(directory.cache().offer(live));

        const auto projected = directory.shown(restored);
        QCOMPARE(projected.value("displayName").toString(), QStringLiteral("Live Alice"));
        QCOMPARE(projected.value("avatarUrl").toString(), QStringLiteral("https://api.test/users/7/avatar/live"));
        const auto identity = directory.identity(restored, QStringLiteral("7"));
        QCOMPARE(identity.label, QStringLiteral("Live Alice"));
        QCOMPARE(identity.avatarUrl, QStringLiteral("https://api.test/users/7/avatar/live"));
    }

    void anAnimatedFileBecomesAReelOfItsCroppedFrames() {
        // Three frames of 40x20, 200 ms each: red, green, blue.
        const QByteArray gif = QByteArray::fromHex(
            "4749463839612800140000000021ff0b4e45545343415045322e30030100000021f90400140000002c000000002800140081ff0000"
            "00ff000000ff000000021a848fa9cbed0fa39cb4da8bb3debcfb0f86e24896e689a6ea8a150021f90400140000002c000000002800"
            "140081ff000000ff000000ff000000021a8c8fa9cbed0fa39cb4da8bb3debcfb0f86e24896e689a6ea8a150021f90400140000002c"
            "000000002800140081ff000000ff000000ff000000021a948fa9cbed0fa39cb4da8bb3debcfb0f86e24896e689a6ea8a15003b");
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("avatar.gif"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(gif) == gif.size());
        file.close();

        const auto reel = avatarReel(path, 4.0, 0, 0);
        QVERIFY(reel.has_value());
        QCOMPARE(reel->frames, 3);
        QCOMPARE(reel->fps, 5);
        const QImage frames = QImage::fromData(reel->jpeg, "JPG");
        QCOMPARE(frames.size(), QSize(3 * 192, 192));
        const auto dominant = [&frames](int frame) {
            const QColor colour(frames.pixel(frame * 192 + 96, 96));
            return colour.red() > 200 ? 'r' : colour.green() > 200 ? 'g' : colour.blue() > 200 ? 'b' : '?';
        };
        QCOMPARE(dominant(0), 'r');
        QCOMPARE(dominant(1), 'g');
        QCOMPARE(dominant(2), 'b');
        // Cropped like the picture: 40x20 at four times fills 160x80 of the 256
        // square, and the rest is the crop's background, give or take the JPEG.
        const QColor corner(frames.pixel(4, 4));
        QVERIFY(qAbs(corner.red() - 0x1e) < 8 && qAbs(corner.green() - 0x1f) < 8 && qAbs(corner.blue() - 0x22) < 8);

        QImage still(40, 20, QImage::Format_RGB32);
        still.fill(Qt::red);
        const QString picture = dir.filePath(QStringLiteral("avatar.png"));
        QVERIFY(still.save(picture));
        QVERIFY(!avatarReel(picture, 4.0, 0, 0));
        QVERIFY(!avatarReel(dir.filePath(QStringLiteral("missing.gif")), 4.0, 0, 0));
    }
};

QTEST_GUILESS_MAIN(TestUserModels)
#include "test_user_models.moc"
