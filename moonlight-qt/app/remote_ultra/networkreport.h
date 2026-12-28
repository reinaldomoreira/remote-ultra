#pragma once

#include "connectionpath.h"

#include <QCoreApplication>
#include <QList>
#include <QString>

#include <optional>

// A local record of how attempts to stream went, for the user to copy. It is never sent anywhere.
// It names no computer, address or network, so two networks can't be told apart: any mark made from what a
// computer or network is called could be matched by whoever knows those names.
struct NetworkReport
{
    static constexpr int SUCCESS_MS = 15000; // the first video must come within this
    static constexpr int MAX_ATTEMPTS = 500;

    struct Attempt
    {
        qint64 time = 0; // seconds since the epoch
        ConnectionPath::Kind path = ConnectionPath::Kind::NotChecked;
        QString hostNetwork; // the host's RuNetwork
        bool continued = false; // it took over another stream, after a loss or to change something
        QString stage; // where it failed. Fixed English words, never text of the host
        int error = 0; // of that stage
        std::optional<int> firstFrameMs;

        // Only the first failure counts, and none after there was video
        void fail(const QString& where, int code);
        bool succeeded() const { return firstFrameMs && *firstFrameMs <= SUCCESS_MS; }
    };

    // Completes an attempt that ended after elapsedMs. Empty if it was closed too early to tell anything.
    static std::optional<Attempt> finished(Attempt attempt, int elapsedMs);

    static QString filePath();

    // For several processes at once. Drops the oldest attempts beyond MAX_ATTEMPTS.
    static bool add(const QString& path, const Attempt& attempt);
    // No stream began, because the computer never answered
    static void addUnreachable(bool continued);
    // end: tunnel::End
    static void addTunnelFailure(int end);
    static QList<Attempt> read(const QString& path);

    static QString summary(const QList<Attempt>& attempts);

    // Puts the summary on the clipboard and returns it
    static QString copy();

    Q_DECLARE_TR_FUNCTIONS(NetworkReport)
};
