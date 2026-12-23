#pragma once

#include <Limelight.h>
#include <SDL.h>

#include <QFile>
#include <QTextStream>

#include <chrono>
#include <cstdint>
#include <vector>

inline std::vector<std::pair<int64_t, int64_t>> csEnqueued; // TEMPORARY: pts, enqueue time

// Per-frame times for tooling/latency.mjs, off unless REMOTE_ULTRA_LATENCY_TRACE names a file.
// Each line is "pts,decoded,render,present": the RTP timestamp, then steady_clock microseconds,
// which the host on the same machine shares.
class LatencyTrace
{
public:
    LatencyTrace()
    {
        if (!qEnvironmentVariableIsEmpty("REMOTE_ULTRA_LATENCY_TRACE")) {
            m_Rows.reserve(1 << 20);
        }
    }

    ~LatencyTrace()
    {
        if (m_Rows.empty()) {
            return;
        }

        QFile file(qEnvironmentVariable("REMOTE_ULTRA_LATENCY_TRACE"));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Could not write the latency trace");
            return;
        }

        const int64_t offset = std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch()).count() -
                               (int64_t)LiGetMicroseconds();
        QTextStream out(&file);
        size_t e = 0;
        for (const Row& row : m_Rows) {
            while (e < csEnqueued.size() && csEnqueued[e].first != row.pts) e++;
            if (e == csEnqueued.size()) break;
            out << csEnqueued[e].second + offset << ',';
            out << row.pts << ',' << row.decoded + offset << ',' << row.render + offset << ',' << row.present + offset << '\n';
        }
    }

    // Never allocates: this runs between two frames. Times are from LiGetMicroseconds().
    void add(int64_t pts, int64_t decoded, int64_t render, int64_t present)
    {
        if (m_Rows.size() < m_Rows.capacity()) {
            m_Rows.push_back({pts, decoded, render, present});
        }
    }

private:
    struct Row {
        int64_t pts, decoded, render, present;
    };

    std::vector<Row> m_Rows;
};
