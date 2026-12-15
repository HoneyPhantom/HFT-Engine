#include "hft/telemetry/async_logger.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#include "hft/common/testing.hpp"

using hft::telemetry::AsyncLogger;
using hft::telemetry::LogLevel;

HFT_TEST("async_logger_non_blocking_saturation_and_flush") {
    std::FILE* tmp = std::tmpfile();
    HFT_REQUIRE(tmp != nullptr);

    {
        AsyncLogger logger(tmp, LogLevel::kInfo, false);
        for (int i = 0; i < 9000; ++i) {
            (void)logger.try_logf(LogLevel::kInfo, "msg %d", i);
        }
        HFT_CHECK(logger.dropped_count() > 0);

        logger.start();
        logger.flush();
        logger.stop();
        HFT_CHECK(logger.logged_count() == AsyncLogger::kQueueCapacity);
    }

    std::rewind(tmp);
    char line[256];
    int lines = 0;
    bool has_first = false;
    while (std::fgets(line, sizeof(line), tmp) != nullptr) {
        if (std::strstr(line, "#0 [INFO ] msg 0") != nullptr) {
            has_first = true;
        }
        ++lines;
    }
    HFT_CHECK(has_first);
    HFT_CHECK(lines == static_cast<int>(AsyncLogger::kQueueCapacity));
    std::fclose(tmp);
}

HFT_TEST("async_logger_level_filtering") {
    std::FILE* tmp = std::tmpfile();
    HFT_REQUIRE(tmp != nullptr);

    AsyncLogger logger(tmp, LogLevel::kWarn, false);
    logger.start();
    HFT_CHECK(logger.try_log(LogLevel::kInfo, "ignored"));
    HFT_CHECK(logger.try_log(LogLevel::kError, "kept"));
    logger.flush();
    logger.stop();

    HFT_CHECK(logger.logged_count() == 1);
    std::fclose(tmp);
}

HFT_TEST_MAIN()
