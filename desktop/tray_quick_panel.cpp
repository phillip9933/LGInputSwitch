#include "tray_quick_panel.h"
#include "profiles.h"
#include <QtWidgets>
#include <algorithm>
#ifdef LG_HAVE_PLASMA_TRAY_PLACEMENT
#include <KWayland/Client/connection_thread.h>
#include <KWayland/Client/plasmashell.h>
#include <KWayland/Client/registry.h>
#include <KWayland/Client/surface.h>
#endif

TrayQuickPanel::TrayQuickPanel(QWidget *owner, QSystemTrayIcon *tray, std::function<void()> openWorkspace,
                               std::function<void()> togglePanel)
    : QDialog(owner, Qt::Popup)
{
#ifdef LG_HAVE_PLASMA_TRAY_PLACEMENT
    using namespace KWayland::Client;
    auto *connection = QGuiApplication::platformName().startsWith("wayland")
        ? ConnectionThread::fromApplication(this) : nullptr;
    if (connection)
    {
        auto *registry = new Registry(this);
        registry->create(connection);
        registry->setup();
        connection->roundtrip();
        const auto global = registry->interface(Registry::Interface::PlasmaShell);
        if (global.name && global.version >= 7)
        {
            shell_ = registry->createPlasmaShell(global.name, global.version, registry);
            // The compositor places a toplevel. An xdg popup would instead
            // need a parent surface owned by the panel hosting the tray icon.
            setWindowFlags(Qt::Tool | Qt::FramelessWindowHint);
        }
    }
#endif
    setObjectName("quickPanel");
    setWindowTitle("LG Input Switch");
    auto *quickLayout = new QVBoxLayout(this);
    auto *quickContent = new QWidget;
    quickItems_ = new QVBoxLayout(quickContent);
    quickItems_->setContentsMargins(0, 0, 4, 0);
    quickItems_->setSizeConstraint(QLayout::SetMinimumSize);
    quickScroll_ = new QScrollArea;
    quickScroll_->setObjectName("quickScroll");
    quickScroll_->setWidgetResizable(true);
    quickScroll_->setFrameShape(QFrame::NoFrame);
    quickScroll_->setMinimumSize(0, 0);
    quickScroll_->setWidget(quickContent);
    quickScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    quickScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    quickLayout->addWidget(quickScroll_, 1);
    quickStatus_ = new QLabel;
    quickStatus_->setTextFormat(Qt::PlainText);
    quickStatus_->setWordWrap(true);
    quickStatus_->setObjectName("muted");
    connect(this, &QDialog::finished, quickStatus_, &QLabel::clear);
    quickLayout->addWidget(quickStatus_);
    openButton_ = new QPushButton("Open LG Input Switch");
    connect(openButton_, &QPushButton::clicked, this, [this, openWorkspace] { hide(); openWorkspace(); });
    quickLayout->addWidget(openButton_);
    auto *click = new QTimer(this);
    click->setSingleShot(true);
    connect(click, &QTimer::timeout, this, togglePanel);
    connect(tray, &QSystemTrayIcon::activated, this, [this, click, openWorkspace](auto reason) {
        // Plasma may deliver two Trigger events instead of DoubleClick.
        if (reason == QSystemTrayIcon::DoubleClick ||
            (reason == QSystemTrayIcon::Trigger && click->isActive()))
        {
            click->stop();
            hide();
            openWorkspace();
        }
        else if (reason == QSystemTrayIcon::Trigger)
        {
            click->start(QApplication::doubleClickInterval());
        }
        else
        {
            click->stop();
        }
    });
}

void TrayQuickPanel::setContents(const DesktopWorkspace &workspace,
                                 const std::function<void(QVBoxLayout *, const SavedMonitor &)> &addMonitor,
                                 const std::function<bool(const QString &)> &canUseProfile,
                                 const std::function<void(const QString &, const QString &)> &send)
{
    while (auto *item = quickItems_->takeAt(0))
    {
        if (auto *widget = item->widget())
        {
            widget->hide();
            widget->setParent(nullptr);
            widget->deleteLater();
        }
        delete item;
    }
    auto heading = [this](const QString &name) {
        auto *label = new QLabel(name);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setObjectName("trayHeading");
        quickItems_->addWidget(label);
    };
    auto separator = [this] {
        quickItems_->addSpacing(5);
        auto *line = new QWidget;
        line->setObjectName("workspaceDivider");
        line->setFixedHeight(1);
        quickItems_->addWidget(line);
        quickItems_->addSpacing(5);
    };
    bool first = true;
    for (const auto &m : workspace.monitors)
    {
        if (!first)
            separator();
        first = false;
        heading(m.name);
        addMonitor(quickItems_, m);
    }
    bool grouped = false;
    const auto isGroup = [](const MonitorProfile &p) {
        return p.monitors.size() > 1 && std::any_of(p.actions.cbegin(), p.actions.cend(),
            [](const ProfileAction &a) { return a.enabled; });
    };
    const auto groups = std::count_if(workspace.profiles.cbegin(), workspace.profiles.cend(), isGroup);
    for (const auto &p : workspace.profiles)
    {
        if (!isGroup(p))
            continue;
        if (!grouped)
        {
            separator();
            heading("Switch monitors together");
            grouped = true;
        }
        auto *row = new QWidget;
        auto *grid = new QGridLayout(row);
        grid->setContentsMargins(0, 0, 0, 0);
        int index = 0;
        for (const auto &a : p.actions)
        {
            if (!a.enabled)
                continue;
            auto *button = new QPushButton(a.name);
            button->setMinimumHeight(32);
            button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            button->setToolTip(p.name);
            button->setAccessibleName(p.name + " · " + a.name);
            button->setObjectName("group-input");
            button->setEnabled(canUseProfile(p.id));
            grid->addWidget(button, index / 2, index % 2);
            ++index;
            connect(button, &QPushButton::clicked, this,
                    [send, profileId = p.id, actionId = a.id] { send(profileId, actionId); });
        }
        if (groups > 1)
            heading(p.name);
        quickItems_->addWidget(row);
    }
    quickItems_->addStretch();
    quickItems_->parentWidget()->ensurePolished();
    quickItems_->invalidate();
    quickItems_->activate();
}

void TrayQuickPanel::setStatus(const QString &message)
{
    quickStatus_->setText(message);
}

void TrayQuickPanel::showByTray(const QRect &icon)
{
    ensurePolished();
    auto *screen = QGuiApplication::screenAt(icon.center());
    const auto area = (screen ? screen : QGuiApplication::primaryScreen())->availableGeometry();
    const int width = qMin(420, area.width());
    const auto margins = layout()->contentsMargins();
    const int frame = 2 * quickScroll_->frameWidth();
    const int contentWidth = width - margins.left() - margins.right() - frame;
    const int contentHeight = qMax(quickItems_->sizeHint().height(),
                                  quickItems_->minimumHeightForWidth(contentWidth));
    const int chromeHeight = margins.top() + margins.bottom() + 2 * layout()->spacing() + frame +
                             quickStatus_->sizeHint().height() + openButton_->sizeHint().height();
    const int height = qMin(qMax(220, contentHeight + chromeHeight), area.height());
    resize(width, height);
    openAtTray(menuPosition(area, icon, {width, height}));
}

QPoint TrayQuickPanel::menuPosition(const QRect &area, const QRect &icon, const QSize &size)
{
    const auto center = icon.center();
    const int left = qAbs(icon.left() - area.left());
    const int right = qAbs(area.right() - icon.right());
    const int top = qAbs(icon.top() - area.top());
    const int bottom = qAbs(area.bottom() - icon.bottom());
    const int edge = std::min({left, right, top, bottom});
    QPoint pos;
    if (edge == bottom || edge == top)
        pos = {center.x() - size.width() / 2,
               edge == bottom ? icon.top() - size.height() : icon.bottom() + 1};
    else
        pos = {edge == left ? icon.right() + 1 : icon.left() - size.width(),
               center.y() - size.height() / 2};
    return {qBound(area.left(), pos.x(), area.right() + 1 - size.width()),
            qBound(area.top(), pos.y(), area.bottom() + 1 - size.height())};
}

void TrayQuickPanel::openAtTray(const QPoint &fallbackPosition)
{
#ifdef LG_HAVE_PLASMA_TRAY_PLACEMENT
    using namespace KWayland::Client;
    if (shell_)
    {
        // openUnderCursor applies before the first buffer of a surface.
        // Create a fresh native window for each click, retaining the widgets.
        destroy();
        winId();
        if (auto *surface = Surface::fromWindow(windowHandle()))
        {
            auto *popup = shell_->createSurface(surface, surface);
            popup->setRole(PlasmaShellSurface::Role::AppletPopup);
            popup->setSkipTaskbar(true);
            popup->setSkipSwitcher(true);
            popup->openUnderCursor();
            show();
            windowHandle()->requestActivate();
            return;
        }
    }
#endif
    move(fallbackPosition);
    show();
}

bool TrayQuickPanel::event(QEvent *event)
{
#ifdef LG_HAVE_PLASMA_TRAY_PLACEMENT
    if (shell_ && event->type() == QEvent::WindowDeactivate && isVisible())
        hide();
#endif
    return QDialog::event(event);
}
