#include <ocdb/syzygy_files.hpp>

#include <catch2/catch_test_macros.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>

TEST_CASE("Syzygy catalog ships size and SHA-256 metadata for standard tables", "[syzygy]")
{
    const auto& catalog = ocdb::services::syzygyCatalog();
    REQUIRE(catalog.size() == 3022);
    const auto file = std::ranges::find(catalog, QStringLiteral("KQvK.rtbw"), &ocdb::services::SyzygyFile::name);
    REQUIRE(file != catalog.end());
    CHECK(file->pieces() == 3);
    CHECK(file->bytes == 272);
    CHECK(file->sha256.size() == 32);
}

TEST_CASE("Syzygy downloads publish only complete matching files", "[syzygy][network]")
{
    if (!qEnvironmentVariableIsSet("OCDB_TEST_SYZYGY_DOWNLOAD")) SKIP("Set OCDB_TEST_SYZYGY_DOWNLOAD to test the Lichess mirror.");
    const auto& catalog = ocdb::services::syzygyCatalog();
    const auto file = std::ranges::find(catalog, QStringLiteral("KQvK.rtbw"), &ocdb::services::SyzygyFile::name);
    REQUIRE(file != catalog.end());
    QTemporaryDir folder(QDir::temp().filePath(QStringLiteral("syzygy-é-XXXXXX")));
    REQUIRE(folder.isValid());
    ocdb::services::SyzygyDownload download;
    const auto fetch = [&](const ocdb::services::SyzygyFile& item, bool cancel = false) {
        QEventLoop loop;
        QString result;
        bool finished = false;
        bool cancelled = false;
        const auto signal = QObject::connect(&download, &ocdb::services::SyzygyDownload::finished, &loop,
            [&](const QString& error, bool stopped) { result = error; cancelled = stopped; finished = true; loop.quit(); });
        QTimer::singleShot(18000, &loop, &QEventLoop::quit);
        download.start(folder.path(), {item});
        if (cancel) download.cancel();
        if (!finished) loop.exec();
        QObject::disconnect(signal);
        REQUIRE(finished);
        CHECK(cancelled == cancel);
        return result;
    };
    const auto destination = QDir(folder.path()).filePath(file->name);
    auto invalid = *file;
    invalid.sha256.fill('0');
    CHECK_FALSE(fetch(invalid).isEmpty());
    CHECK_FALSE(QFile::exists(destination));
    CHECK(fetch(*file, true).isEmpty());
    CHECK_FALSE(QFile::exists(destination));
    const auto error = fetch(*file);
    INFO(error.toStdString());
    REQUIRE(error.isEmpty());
    QFile output(destination);
    REQUIRE(output.open(QIODevice::ReadOnly));
    CHECK(QCryptographicHash::hash(output.readAll(), QCryptographicHash::Sha256) == file->sha256);
}
