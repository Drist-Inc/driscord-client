#include "app/ProcessMemory.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QTest>

namespace {
    QHash<QString, QString> reportFields(const QString& report) {
        QHash<QString, QString> fields;
        for (const auto& field : report.split(' ')) {
            const auto separator = field.indexOf('=');
            if (separator > 0)
                fields.insert(field.left(separator), field.mid(separator + 1));
        }
        return fields;
    }
} // namespace

class TestProcessMemory final : public QObject {
    Q_OBJECT

private slots:
    void reportsCurrentProcessMemoryInBytes() {
        ProcessMemorySampler sampler;
        const QString report = sampler.sample();
        QVERIFY2(!report.contains(QStringLiteral("error=")), qPrintable(report));
        QHash<QString, QString> fields;
        for (const auto& field : report.split(' ')) {
            const auto separator = field.indexOf('=');
            QVERIFY2(separator > 0, qPrintable(report));
            fields.insert(field.left(separator), field.mid(separator + 1));
        }
        QCOMPARE(fields.value(QStringLiteral("pid")).toLongLong(), QCoreApplication::applicationPid());
        QCOMPARE(fields.value(QStringLiteral("scope")), QStringLiteral("main_process"));
        QCOMPARE(fields.value(QStringLiteral("includes_children")), QStringLiteral("false"));
        QStringList bytes{QStringLiteral("resident_bytes"), QStringLiteral("peak_resident_bytes")};
#if defined(Q_OS_WIN)
        QCOMPARE(fields.value(QStringLiteral("source")), QStringLiteral("psapi"));
        bytes << QStringLiteral("private_bytes") << QStringLiteral("system_available_bytes");
        QVERIFY(fields.value(QStringLiteral("handles")).toULongLong() > 0);
#elif defined(Q_OS_DARWIN)
        QCOMPARE(fields.value(QStringLiteral("source")), QStringLiteral("mach"));
        bytes << QStringLiteral("footprint_bytes") << QStringLiteral("virtual_bytes");
#else
        QCOMPARE(fields.value(QStringLiteral("source")), QStringLiteral("proc_status"));
        bytes << QStringLiteral("anonymous_resident_bytes") << QStringLiteral("virtual_bytes");
        QVERIFY(fields.value(QStringLiteral("threads")).toULongLong() > 0);
        QVERIFY(fields.contains(QStringLiteral("swap_bytes")));
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        for (const auto* key : {"file_resident_bytes", "shared_memory_resident_bytes"}) {
            bool valid = false;
            fields.value(QLatin1String(key)).toULongLong(&valid);
            QVERIFY(valid);
        }
#if defined(__GLIBC__)
        QCOMPARE(fields.value(QStringLiteral("glibc_profile")), QStringLiteral("system"));
#if __GLIBC_PREREQ(2, 33)
        for (const auto* key : {"heap_used_bytes", "heap_free_bytes", "heap_mapped_bytes"}) {
            bool valid = false;
            fields.value(QLatin1String(key)).toULongLong(&valid);
            QVERIFY(valid);
        }
#endif
#endif
#endif
#endif
        for (const auto& key : bytes) {
            bool valid = false;
            const auto value = fields.value(key).toULongLong(&valid);
            QVERIFY2(valid && value > 0, qPrintable(report));
        }
    }

    void measuresIntervalsAndLinuxProcessResources() {
        ProcessMemorySampler sampler;
        QElapsedTimer elapsed;
        elapsed.start();
        const auto baseline = reportFields(sampler.sample());
        const auto baselineEnd = elapsed.elapsed();
        QCOMPARE(baseline.value(QStringLiteral("sample_interval_ms")), QStringLiteral("n/a"));
#ifdef Q_OS_LINUX
        QCOMPARE(baseline.value(QStringLiteral("cpu_pct")), QStringLiteral("n/a"));
        QCOMPARE(baseline.value(QStringLiteral("major_faults_delta")), QStringLiteral("n/a"));
        const auto baselineFds = baseline.value(QStringLiteral("open_fds")).toInt();
        QVERIFY(baselineFds > 0);
        QVERIFY(baseline.value(QStringLiteral("system_available_bytes")).toULongLong() > 0);
        bool valid = false;
        baseline.value(QStringLiteral("system_swap_free_bytes")).toULongLong(&valid);
        QVERIFY(valid);
        QFile descriptors[4];
        for (auto& descriptor : descriptors) {
            descriptor.setFileName(QStringLiteral("/dev/null"));
            QVERIFY(descriptor.open(QIODevice::ReadOnly));
        }
#endif
        QTest::qSleep(10);
        const auto nextStart = elapsed.elapsed();
        const auto next = reportFields(sampler.sample());
        const auto interval = next.value(QStringLiteral("sample_interval_ms")).toLongLong();
        // Bracket both sample timestamps, allowing for truncation to whole milliseconds.
        QVERIFY(interval >= nextStart - baselineEnd - 1);
        QVERIFY(interval <= elapsed.elapsed());
        QVERIFY(next.value(QStringLiteral("uptime_ms")).toLongLong() >=
                baseline.value(QStringLiteral("uptime_ms")).toLongLong() + interval);
#ifdef Q_OS_LINUX
        bool cpuValid = false;
        const auto cpu = next.value(QStringLiteral("cpu_pct")).toDouble(&cpuValid);
        QVERIFY(cpuValid && cpu >= 0);
        QVERIFY(next.value(QStringLiteral("major_faults_delta")) != QStringLiteral("n/a"));
        const auto opened = next.value(QStringLiteral("open_fds")).toInt();
        QVERIFY(opened >= baselineFds + 3);
        for (auto& descriptor : descriptors) descriptor.close();
        const auto released = reportFields(sampler.sample());
        const auto remaining = released.value(QStringLiteral("open_fds")).toInt();
        QVERIFY(remaining > 0 && remaining <= baselineFds + 1);
        QVERIFY(remaining <= opened - 3);
#endif
    }
};

QTEST_GUILESS_MAIN(TestProcessMemory)
#include "test_process_memory.moc"
