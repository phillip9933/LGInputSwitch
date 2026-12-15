#pragma once
#include "platform.h"
#include <optional>

class QWidget;

// The test is independent of profiles and has no arbitrary register or bus selector.
struct AmdInputTest
{
    int adapter, display;
    QString identity, method;
    int hdmi;
    QStringList arguments() const;
    lg::InputCommand command() const;
    QJsonObject report(const QString &status, std::optional<int> nativeCode = {}) const;
};

std::optional<AmdInputTest> ParseAmdInputTest(const QStringList &args);
bool MatchesAmdTestMonitor(const AmdInputTest &test, const Discovery &live);
std::optional<AmdInputTest> ChooseAmdInputTest(QWidget *parent, Discovery discovery);
QJsonObject RunAmdInputTest(const AmdInputTest &test);
#ifdef Q_OS_WIN
int AmdInputTestChild(int argc, char **argv);
#endif
