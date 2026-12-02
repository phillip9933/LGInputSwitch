#pragma once

#include <QDialog>
#include <functional>

class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class QSystemTrayIcon;
struct DesktopWorkspace;
struct SavedMonitor;

namespace KWayland::Client { class PlasmaShell; }

class TrayQuickPanel : public QDialog
{
#ifdef LG_HAVE_PLASMA_TRAY_PLACEMENT
    KWayland::Client::PlasmaShell *shell_ = nullptr;
#endif
    QVBoxLayout *quickItems_;
    QScrollArea *quickScroll_;
    QLabel *quickStatus_;
    QPushButton *openButton_;

    void openAtTray(const QPoint &fallbackPosition);

  public:
    explicit TrayQuickPanel(QWidget *owner, QSystemTrayIcon *tray, std::function<void()> openWorkspace,
                            std::function<void()> togglePanel);
    static QPoint menuPosition(const QRect &area, const QRect &icon, const QSize &size);
    void showByTray(const QRect &icon);
    void setStatus(const QString &message);
    void setContents(const DesktopWorkspace &workspace,
                     const std::function<void(QVBoxLayout *, const SavedMonitor &)> &addMonitor,
                     const std::function<bool(const QString &)> &canUseProfile,
                     const std::function<void(const QString &, const QString &)> &send);

  protected:
    bool event(QEvent *event) override;
};
