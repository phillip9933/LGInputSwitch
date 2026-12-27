#include "../desktop/amd_input_test.h"
#include "../desktop/diagnostics.h"
#include <QtWidgets>
#include <cstdlib>
#include <iostream>

namespace
{
void Check(bool ok, const char *detail)
{
    if (!ok)
    {
        std::cerr << detail << '\n';
        std::exit(1);
    }
}
}

void TestAmdInputDialog()
{
    DesktopMonitor target{"LG ULTRAWIDE · Adapter 0 / Display 1", 0, 1, false, QString(64, 'a'), {}, {}, {}, {}};
    target.hardware = {{"manufacturer", "GSM"}, {"edid_valid", true}};
    Discovery live{{target}, {}};
    const AmdInputTest test{0, 1, target.identity, "ddc2", AmdInput::Hdmi2};
    Check(ParseAmdInputTest(test.arguments()).has_value() && AmdTestTargetStatus(test, live) == "ok",
          "Unique LG display unavailable");
    for (int i = 0; i < test.arguments().size(); ++i)
    {
        auto args = test.arguments();
        args[i] = i == 5 ? "3" : "invalid";
        Check(!ParseAmdInputTest(args), "Malformed test arguments accepted");
    }
    Check(!ParseAmdInputTest(test.arguments().mid(0, 5)) && !ParseAmdInputTest(test.arguments() << "extra"),
          "Unexpected argument count accepted");
    Check(AmdTestTargetStatus(test, {}) == "not_found" &&
              AmdTestTargetStatus(test, {{target, target}, {}}) == "ambiguous",
          "Missing or duplicate monitor accepted");
    const QStringList reasons{"identity_changed", "route_changed", "invalid_target", "invalid_target", "route_changed"};
    for (int i = 0; i < 5; ++i)
    {
        auto changed = target;
        if (i == 0) changed.identity = QString(64, 'b');
        if (i == 1) changed.display = 2;
        if (i == 2) changed.hardware["manufacturer"] = "DEL";
        if (i == 3) changed.hardware["edid_valid"] = false;
        if (i == 4) changed.transport = "windows-ddc";
        Check(AmdTestTargetStatus(test, {{changed}, {}}) == reasons[i], "Incorrect report for a changed display");
    }
    for (int choice : {-1, 0, 1, 2, 3, 4})
    {
        QTimer::singleShot(0, [choice] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            Check(dialog, "AMD test dialog missing");
            const auto fields = dialog->findChildren<QComboBox *>();
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            Check(fields.size() == 4 && buttons && buttons->button(QDialogButtonBox::Cancel)->isDefault(),
                  "AMD test needs an explicit switch");
            if (choice < 0)
            {
                for (auto *button : buttons->buttons())
                    if (buttons->buttonRole(button) == QDialogButtonBox::AcceptRole)
                        Check(!button->isEnabled(), "Test enabled without a monitor");
                buttons->button(QDialogButtonBox::Cancel)->click();
                return;
            }
            fields[1]->setCurrentIndex(1);
            fields[2]->setCurrentIndex(choice == 4 ? 3 : choice == 3 ? 2 : 1);
            fields[3]->setCurrentIndex(choice % 3);
            Check(fields[3]->isEnabled() == (choice != 4), "Read-only mode enabled the write method");
            if (choice == 0 && !qEnvironmentVariableIsEmpty("LG_TEST_CAPTURE_DIR"))
            {
                const auto theme = dialog->palette().window().color().lightness() < 128 ? "dark" : "light";
                Check(dialog->grab().save(qEnvironmentVariable("LG_TEST_CAPTURE_DIR") + "/amd-" + theme + ".png"),
                      "AMD dialog capture failed");
            }
            for (auto *button : buttons->buttons())
                if (buttons->buttonRole(button) == QDialogButtonBox::AcceptRole)
                {
                    button->click();
                    return;
                }
            Check(false, "Switch once button missing");
        });
        const auto selected = ChooseAmdInputTest(nullptr, choice < 0 ? Discovery{} : live);
        if (choice < 0)
        {
            Check(!selected, "Cancel returned a command");
            continue;
        }
        if (choice == 4)
        {
            Check(selected && selected->destination == AmdInput::ReadOnly &&
                      !ParseAmdInputTest(selected->arguments()), "Read-only mode generated a switch request");
            continue;
        }
        Check(selected && selected->identity == target.identity && ParseAmdInputTest(selected->arguments()),
              "Dialog did not generate a valid targeted request");
        const auto cmd = selected->command();
        if (choice == 3)
        {
            auto dp = *selected;
            Check(cmd.value == 0xd0 && cmd.featureCode == 0xf4, "Wrong LG DisplayPort command");
            dp.method = "windows";
            Check(dp.command().featureCode == 0x60 && dp.command().value == 0x0f, "Wrong standard DisplayPort command");
            continue;
        }
        Check(selected->method == QStringList{"ddc2", "windows", "adl"}[choice] &&
                  cmd.value == (choice == 1 ? 0x12u : 0x91u) && cmd.featureCode == (choice == 1 ? 0x60u : 0xf4u),
              "HDMI 2 test method or command changed");
        DiagnosticSnapshot snapshot;
        snapshot.amdInputTests.append(selected->report("accepted", 0));
        const auto json = FormatDesktopDiagnostics(snapshot, {}, false);
        Check(json.contains("amd_input_tests") && !json.contains(target.identity) &&
                  !json.contains(target.label) && json.contains("\"physical_switch_verified\": false"),
              "Test report lost results, exposed monitor identity or claimed success");
    }
    for (bool skip : {true, false})
    {
        QTimer::singleShot(0, [skip] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            Check(dialog, "Observation dialog missing");
            if (!qEnvironmentVariableIsEmpty("LG_TEST_CAPTURE_DIR"))
            {
                const auto theme = dialog->palette().window().color().lightness() < 128 ? "dark" : "light";
                Check(dialog->grab().save(qEnvironmentVariable("LG_TEST_CAPTURE_DIR") + "/observed-" + theme + ".png"),
                      "Observation capture failed");
            }
            for (auto *button : dialog->findChildren<QPushButton *>())
                if (button->text() == (skip ? "Skip" : "Brief black screen, then back"))
                {
                    button->click();
                    return;
                }
            Check(false, "Observation button missing");
        });
        Check(ObserveAmdInputTest(nullptr, test) == (skip ? "unknown" : "blink_then_returned"),
              "Physical observation lost or fabricated");
    }
}
