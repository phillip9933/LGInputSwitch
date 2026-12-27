#pragma once
#include "platform.h"
#include <optional>

class QWidget;

enum class AmdInput { Hdmi1, Hdmi2, DisplayPort, ReadOnly };

QString AmdDestinationName(AmdInput input);

// The test is independent of profiles and has no arbitrary register or bus selector.
struct AmdInputTest
{
    int adapter, display;
    QString identity, method;
    AmdInput destination;
    QString visibleBefore = "unknown";
    QJsonObject hardware{};
    QStringList arguments() const;
    lg::InputCommand command() const;
    QJsonObject report(const QString &status, std::optional<int> nativeCode = {}) const;
};

std::optional<AmdInputTest> ParseAmdInputTest(const QStringList &args);
QString AmdTestTargetStatus(const AmdInputTest &test, const Discovery &live);
std::optional<AmdInputTest> ChooseAmdInputTest(QWidget *parent, Discovery discovery);
QString AmdInputTestSummary(const QJsonObject &result);
QString ObserveAmdInputTest(QWidget *parent, const AmdInputTest &test);
QJsonObject RunAmdInputTest(const AmdInputTest &test);
#ifdef Q_OS_WIN
int AmdInputTestChild(int argc, char **argv);
#endif
