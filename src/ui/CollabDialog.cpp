#include "ui/CollabDialog.h"

#include "ui/CollabPanel.h"
#include "ui/RolesEditor.h"
#include "ui/ShareListsEditor.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

namespace quewi::ui {

namespace {

constexpr int kCodeDigits = 6;
constexpr int kDialogWidth = 480;
constexpr int kPeopleHeight = 96;      // three people without scrolling
constexpr int kHostAddressRole = Qt::UserRole;       // QString
constexpr int kHostPortRole    = Qt::UserRole + 1;   // quint16
constexpr int kHostKeyRole     = Qt::UserRole + 2;   // "address|port"

QLabel *caption(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:700; letter-spacing:1px;")
                         .arg(Theme::tokens().ink60.name()));
    return l;
}

QLabel *quiet(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setWordWrap(true);
    l->setStyleSheet(QStringLiteral("color:%1;").arg(Theme::tokens().ink60.name()));
    return l;
}

// The one amber button per view (Start hosting / Join) — same treatment as
// the Welcome window's "Create new show".
void makePrimary(QPushButton *b)
{
    const auto &tk = Theme::tokens();
    b->setStyleSheet(QStringLiteral(
        "QPushButton { background:%1; color:%2; border:1px solid %1; border-radius:3px;"
        "              padding:7px 20px; min-height:26px; font-weight:600; }"
        "QPushButton:hover    { background:%3; border-color:%3; }"
        "QPushButton:pressed  { background:%4; border-color:%4; }"
        "QPushButton:focus    { border:2px solid %5; padding:6px 19px; }"
        "QPushButton:disabled { background:%6; color:%7; border-color:%8; }")
        .arg(tk.accent.name(), tk.inkOnAccent.name(), tk.accentHover.name(), tk.accentSoft.name(),
             tk.ink100.name(), tk.bgPanel.name(), tk.ink40.name(), tk.divider.name()));
}

QPixmap dotPixmap(const QColor &c)
{
    QPixmap pm(20, 20);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(QRectF(5, 5, 10, 10));
    return pm;
}

// "482913" → "482 913": two groups read (and say) better than six digits.
QString groupedCode(const QString &code)
{
    if (code.size() != kCodeDigits) return code;
    return code.left(3) + QChar(0x2009) + QChar(0x2009) + code.mid(3);
}

struct ParsedAddress {
    QString host;
    quint16 port = 0;      // 0 = default
    bool    ok = false;
    bool    badPort = false;
};

// "booth-pc", "192.168.1.20", "192.168.1.20:53561", "[fe80::1]:53561",
// "fe80::1" (a bare IPv6 address has no port).
ParsedAddress parseAddress(const QString &typed)
{
    ParsedAddress out;
    const QString t = typed.trimmed();
    QString portText;
    bool hasPort = false;
    if (t.startsWith(QLatin1Char('['))) {
        const int end = t.indexOf(QLatin1Char(']'));
        if (end < 0) return out;
        out.host = t.mid(1, end - 1).trimmed();
        const QString rest = t.mid(end + 1);
        if (!rest.isEmpty()) {
            if (!rest.startsWith(QLatin1Char(':'))) return out;
            portText = rest.mid(1);
            hasPort = true;
        }
    } else if (t.count(QLatin1Char(':')) == 1) {
        const int colon = t.indexOf(QLatin1Char(':'));
        out.host = t.left(colon).trimmed();
        portText = t.mid(colon + 1);
        hasPort = true;
    } else {
        out.host = t;
    }
    if (out.host.isEmpty()) return out;
    for (const QChar c : out.host)
        if (c.isSpace()) return out;
    if (hasPort) {
        bool isNumber = false;
        const uint port = portText.trimmed().toUInt(&isNumber);
        if (!isNumber || port < 1 || port > 65535) {
            out.badPort = true;
            return out;
        }
        out.port = quint16(port);
    }
    out.ok = true;
    return out;
}

QString addressText(const QHostAddress &address, quint16 port)
{
    QString a = address.toString();
    if (address.protocol() == QAbstractSocket::IPv6Protocol) a = QLatin1Char('[') + a + QLatin1Char(']');
    return port ? QStringLiteral("%1:%2").arg(a).arg(port) : a;
}

} // namespace

CollabDialog::CollabDialog(Mode mode, QWidget *parent)
    : QDialog(parent)
    , m_mode(mode)
{
    setObjectName(QStringLiteral("collabDialog"));
    if (mode == Mode::Host) buildHost();
    else buildJoin();
    fitHeight();
}

// One width, and exactly as tall as what's showing: the Host view grows a
// code card and a people list when hosting starts, and wrapped text makes
// the usual size hints guess wrong.
void CollabDialog::fitHeight()
{
    if (!layout()) return;
    setFixedWidth(kDialogWidth);
    layout()->activate();
    setFixedHeight(layout()->totalHeightForWidth(kDialogWidth));
}

void CollabDialog::showEvent(QShowEvent *event)
{
    fitHeight();          // the theme's fonts are in by now
    QDialog::showEvent(event);
}

bool CollabDialog::event(QEvent *event)
{
    const bool handled = QDialog::event(event);
    // Something inside changed height (the roles editor's "isn't here" note
    // comes and goes): stay exactly as tall as what's showing.
    if (event->type() == QEvent::LayoutRequest && m_roles) fitHeight();
    return handled;
}

// ───────────────────────────── Host ─────────────────────────────

void CollabDialog::buildHost()
{
    const auto &tk = Theme::tokens();
    setWindowTitle(tr("Host this show"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 20);
    root->setSpacing(12);

    auto *title = new QLabel(tr("Host this show"), this);
    title->setStyleSheet(QStringLiteral("font-size:20px; font-weight:600;"));
    root->addWidget(title);

    auto *explain = quiet(tr("This computer keeps the show, runs every GO and saves the file. "
                             "Others on the same network join with a code to follow along and, "
                             "if you allow it, edit."), this);
    explain->setObjectName(QStringLiteral("collabExplain"));
    root->addWidget(explain);

    // The code card — only while hosting.
    m_codeCard = new QWidget(this);
    m_codeCard->setObjectName(QStringLiteral("collabCodeCard"));
    m_codeCard->setAttribute(Qt::WA_StyledBackground, true);
    m_codeCard->setStyleSheet(QStringLiteral(
        "QWidget#collabCodeCard { background:%1; border-radius:4px; }").arg(tk.bgPanel.name()));
    auto *card = new QVBoxLayout(m_codeCard);
    card->setContentsMargins(20, 12, 20, 12);
    card->setSpacing(2);
    auto *codeCaption = caption(tr("JOIN CODE"), m_codeCard);
    codeCaption->setAlignment(Qt::AlignHCenter);
    card->addWidget(codeCaption);
    m_codeLabel = new QLabel(m_codeCard);
    m_codeLabel->setObjectName(QStringLiteral("collabCode"));
    m_codeLabel->setAlignment(Qt::AlignHCenter);
    m_codeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_codeLabel->setStyleSheet(QStringLiteral(
        "color:%1; font-size:52px; font-weight:700; letter-spacing:4px;").arg(tk.ink100.name()));
    card->addWidget(m_codeLabel);
    m_addressLabel = new QLabel(m_codeCard);
    m_addressLabel->setObjectName(QStringLiteral("collabAddressLine"));
    m_addressLabel->setAlignment(Qt::AlignHCenter);
    m_addressLabel->setWordWrap(true);
    m_addressLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_addressLabel->setStyleSheet(QStringLiteral("color:%1;").arg(tk.ink60.name()));
    card->addWidget(m_addressLabel);
    root->addWidget(m_codeCard);

    // What guests may do. Usable before and during hosting.
    auto *toggles = new QVBoxLayout;
    toggles->setSpacing(4);
    auto *checks = new QHBoxLayout;      // side by side: the dialog has to fit a laptop
    checks->setSpacing(28);
    m_allowEdit = new QCheckBox(tr("Guests can edit"), this);
    m_allowEdit->setObjectName(QStringLiteral("collabAllowEdit"));
    m_allowEdit->setChecked(true);
    m_allowEdit->setToolTip(tr("Off: guests follow the show but can't change it."));
    checks->addWidget(m_allowEdit);
    m_allowGo = new QCheckBox(tr("Guests can GO"), this);
    m_allowGo->setObjectName(QStringLiteral("collabAllowGo"));
    m_allowGo->setToolTip(tr("On: guests can GO and Panic on this computer."));
    checks->addWidget(m_allowGo);
    checks->addStretch(1);
    toggles->addLayout(checks);
    // Which cue a guest's GO fires (Part 3): the one standing by on the
    // guest (each operator runs their own place in the show) or the host's.
    auto *goRow = new QHBoxLayout;
    goRow->setSpacing(8);
    auto *goLabel = new QLabel(tr("A guest's GO fires"), this);
    goLabel->setStyleSheet(QStringLiteral("color:%1;").arg(tk.ink60.name()));
    goRow->addWidget(goLabel);
    m_guestGo = new QComboBox(this);
    m_guestGo->setObjectName(QStringLiteral("collabGuestGo"));
    m_guestGo->addItem(tr("their own next cue"), true);
    m_guestGo->addItem(tr("the host's next cue"), false);
    m_guestGo->setToolTip(tr("Their own next cue: the cue standing by (or selected) on the guest "
                             "plays here, and only the guest's playhead moves.\n"
                             "The host's next cue: every GO fires what's standing by on this computer."));
    goRow->addWidget(m_guestGo);
    goRow->addStretch(1);
    toggles->addLayout(goRow);
    m_guestGo->setEnabled(false);
    auto *goHint = quiet(tr("GO and Panic from a guest run here, on this computer. "
                            "Locking Show Mode makes every guest read-only."), this);
    goHint->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(tk.ink40.name()));
    toggles->addWidget(goHint);
    root->addLayout(toggles);

    connect(m_allowEdit, &QCheckBox::toggled, this, &CollabDialog::allowEditChanged);
    connect(m_allowGo, &QCheckBox::toggled, this, &CollabDialog::allowGoChanged);
    connect(m_allowGo, &QCheckBox::toggled, m_guestGo, &QWidget::setEnabled);
    connect(m_guestGo, &QComboBox::activated, this, [this](int i) {
        emit guestGoOwnChanged(m_guestGo->itemData(i).toBool());
    });

    // Which lists guests get (Part 3). Usable before and during hosting.
    auto *shareBox = new QVBoxLayout;
    shareBox->setSpacing(6);
    auto *shareCaption = caption(tr("SHARED WITH GUESTS"), this);
    shareCaption->setObjectName(QStringLiteral("collabShareCaption"));
    shareBox->addWidget(shareCaption);
    m_share = new ShareListsEditor(this);
    shareBox->addWidget(m_share);
    root->addSpacing(2);
    root->addLayout(shareBox);

    // Which computer plays the sound, the picture, the lighting. Usable
    // before and during hosting, like the toggles.
    auto *rolesBox = new QVBoxLayout;
    rolesBox->setSpacing(6);
    auto *rolesCaption = caption(tr("WHO PLAYS WHAT"), this);
    rolesCaption->setObjectName(QStringLiteral("collabRolesCaption"));
    rolesBox->addWidget(rolesCaption);
    m_roles = new RolesEditor(this);
    rolesBox->addWidget(m_roles);
    root->addSpacing(2);
    root->addLayout(rolesBox);

    // Who's here — only while hosting.
    m_peopleHeader = caption(tr("IN THE SHOW"), this);
    root->addWidget(m_peopleHeader);
    m_people = new QListWidget(this);
    m_people->setObjectName(QStringLiteral("collabPeople"));
    m_people->setSelectionMode(QAbstractItemView::NoSelection);
    m_people->setFocusPolicy(Qt::NoFocus);
    m_people->setIconSize(QSize(20, 20));
    m_people->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_people->setTextElideMode(Qt::ElideRight);
    m_people->setFixedHeight(kPeopleHeight);
    m_people->setStyleSheet(QStringLiteral(
        "QListWidget::item { padding:5px 8px; }"
        "QListWidget::item:hover { background:transparent; }"));
    root->addWidget(m_people);
    m_peopleEmpty = new QLabel(tr("No one has joined yet. Give them the code."), this);
    m_peopleEmpty->setObjectName(QStringLiteral("collabPeopleEmpty"));
    m_peopleEmpty->setAlignment(Qt::AlignCenter);
    m_peopleEmpty->setFixedHeight(kPeopleHeight);
    m_peopleEmpty->setStyleSheet(QStringLiteral("background:%1; color:%2; border-radius:4px;")
                                     .arg(tk.bgPanel.name(), tk.ink40.name()));
    root->addWidget(m_peopleEmpty);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("collabStatus"));
    m_status->setWordWrap(true);
    m_status->hide();
    root->addWidget(m_status);

    root->addSpacing(4);
    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    m_closeNote = new QLabel(tr("Hosting carries on when you close this."), this);
    m_closeNote->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(tk.ink40.name()));
    buttons->addWidget(m_closeNote, 1);
    buttons->addStretch(0);
    m_stop = new QPushButton(tr("Stop hosting"), this);
    m_stop->setObjectName(QStringLiteral("collabStop"));
    m_stop->setAutoDefault(false);
    buttons->addWidget(m_stop);
    auto *close = new QPushButton(tr("Close"), this);
    close->setObjectName(QStringLiteral("collabClose"));
    close->setAutoDefault(false);
    buttons->addWidget(close);
    m_start = new QPushButton(tr("Start hosting"), this);
    m_start->setObjectName(QStringLiteral("collabStart"));
    makePrimary(m_start);
    m_start->setDefault(true);
    buttons->addWidget(m_start);
    root->addLayout(buttons);

    connect(m_start, &QPushButton::clicked, this, &CollabDialog::startRequested);
    connect(m_stop, &QPushButton::clicked, this, &CollabDialog::stopRequested);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);

    setCode(QString());
    setPeople({});
    refreshHostView();
}

void CollabDialog::refreshHostView()
{
    if (m_mode != Mode::Host) return;
    m_codeCard->setVisible(m_running);
    m_peopleHeader->setVisible(m_running);
    const bool anyone = m_people->count() > 0;
    m_people->setVisible(m_running && anyone);
    m_peopleEmpty->setVisible(m_running && !anyone);
    m_closeNote->setVisible(m_running);
    m_stop->setVisible(m_running);
    m_start->setVisible(!m_running);
    m_start->setEnabled(!m_busy);
    m_start->setText(m_busy ? tr("Starting…") : tr("Start hosting"));
    m_stop->setEnabled(!m_busy);
}

void CollabDialog::setCode(const QString &code)
{
    m_code = code.trimmed();
    if (!m_codeLabel) return;
    m_codeLabel->setText(m_code.isEmpty() ? QStringLiteral("– – –") : groupedCode(m_code));
}

void CollabDialog::setAddressLine(const QString &line)
{
    if (!m_addressLabel) return;
    m_addressLabel->setText(line);
    m_addressLabel->setVisible(!line.isEmpty());
    fitHeight();
}

void CollabDialog::setAllowEdit(bool on)
{
    if (!m_allowEdit) return;
    const QSignalBlocker block(m_allowEdit);
    m_allowEdit->setChecked(on);
}

void CollabDialog::setAllowGo(bool on)
{
    if (!m_allowGo) return;
    const QSignalBlocker block(m_allowGo);
    m_allowGo->setChecked(on);
    if (m_guestGo) m_guestGo->setEnabled(on);
}

void CollabDialog::setGuestGoOwn(bool own)
{
    if (!m_guestGo) return;
    const QSignalBlocker block(m_guestGo);
    m_guestGo->setCurrentIndex(own ? 0 : 1);
}

bool CollabDialog::guestGoOwn() const { return !m_guestGo || m_guestGo->currentIndex() == 0; }

bool CollabDialog::allowEdit() const { return m_allowEdit && m_allowEdit->isChecked(); }
bool CollabDialog::allowGo() const { return m_allowGo && m_allowGo->isChecked(); }

void CollabDialog::setPeople(const QVector<collab::Person> &people)
{
    if (!m_people) return;
    m_people->clear();
    // The list is about who has joined: this computer isn't news to itself.
    for (const collab::Person &person : people) {
        if (person.host) continue;
        const QString name = person.name.trimmed().isEmpty() ? tr("Someone") : person.name.trimmed();
        auto *item = new QListWidgetItem(QIcon(dotPixmap(CollabPanel::colorFor(person.id))), name, m_people);
        item->setData(Qt::UserRole, person.id);
        item->setToolTip(name);
    }
    m_peopleHeader->setText(m_people->count() > 0 ? tr("IN THE SHOW · %1").arg(m_people->count())
                                                  : tr("IN THE SHOW"));
    refreshHostView();
}

void CollabDialog::setRunning(bool running)
{
    if (m_mode != Mode::Host) return;
    m_running = running;
    m_busy = false;
    refreshHostView();
    if (running) setStatus(QString());
    fitHeight();
}

// ───────────────────────────── Join ─────────────────────────────

void CollabDialog::buildJoin()
{
    const auto &tk = Theme::tokens();
    setWindowTitle(tr("Join a show"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 20);
    root->setSpacing(12);

    auto *title = new QLabel(tr("Join a show"), this);
    title->setStyleSheet(QStringLiteral("font-size:20px; font-weight:600;"));
    root->addWidget(title);

    auto *explain = quiet(tr("Follow and edit a show another quewi is hosting on this network. "
                             "The code is on the host's screen."), this);
    explain->setObjectName(QStringLiteral("collabExplain"));
    root->addWidget(explain);

    auto *nameBox = new QVBoxLayout;
    nameBox->setSpacing(4);
    nameBox->addWidget(caption(tr("YOUR NAME"), this));
    m_name = new QLineEdit(this);
    m_name->setObjectName(QStringLiteral("collabName"));
    m_name->setMaxLength(40);
    m_name->setPlaceholderText(tr("What the others see, e.g. Sam (lighting)"));
    nameBox->addWidget(m_name);
    root->addLayout(nameBox);

    auto *hostsBox = new QVBoxLayout;
    hostsBox->setSpacing(4);
    hostsBox->addWidget(caption(tr("SHOWS ON THIS NETWORK"), this));
    m_hosts = new QListWidget(this);
    m_hosts->setObjectName(QStringLiteral("collabHosts"));
    m_hosts->setSelectionMode(QAbstractItemView::SingleSelection);
    m_hosts->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_hosts->setFixedHeight(136);
    m_hosts->setStyleSheet(QStringLiteral("QListWidget::item { padding:0; }"));
    hostsBox->addWidget(m_hosts);
    m_hostsEmpty = new QLabel(tr("Looking for shows…\nNone found yet. If the host is running, type its address below."),
                              this);
    m_hostsEmpty->setObjectName(QStringLiteral("collabHostsEmpty"));
    m_hostsEmpty->setAlignment(Qt::AlignCenter);
    m_hostsEmpty->setWordWrap(true);
    m_hostsEmpty->setFixedHeight(136);
    m_hostsEmpty->setStyleSheet(QStringLiteral("background:%1; color:%2; border-radius:4px; padding:0 16px;")
                                    .arg(tk.bgPanel.name(), tk.ink40.name()));
    hostsBox->addWidget(m_hostsEmpty);
    root->addLayout(hostsBox);

    auto *fields = new QHBoxLayout;
    fields->setSpacing(12);
    auto *addressBox = new QVBoxLayout;
    addressBox->setSpacing(4);
    addressBox->addWidget(caption(tr("HOST ADDRESS"), this));
    m_address = new QLineEdit(this);
    m_address->setObjectName(QStringLiteral("collabAddress"));
    m_address->setPlaceholderText(tr("Name or IP, e.g. 192.168.1.20"));
    m_address->setToolTip(tr("The host's computer name or IP address. Add :port only if the host shows a "
                             "different port."));
    addressBox->addWidget(m_address);
    fields->addLayout(addressBox, 1);
    auto *codeBox = new QVBoxLayout;
    codeBox->setSpacing(4);
    codeBox->addWidget(caption(tr("CODE"), this));
    m_codeEdit = new QLineEdit(this);
    m_codeEdit->setObjectName(QStringLiteral("collabCodeEdit"));
    m_codeEdit->setPlaceholderText(tr("6 digits"));
    m_codeEdit->setInputMethodHints(Qt::ImhDigitsOnly);
    m_codeEdit->setFixedWidth(132);
    m_codeEdit->setStyleSheet(QStringLiteral("QLineEdit { font-weight:600; letter-spacing:3px; }"));
    codeBox->addWidget(m_codeEdit);
    fields->addLayout(codeBox, 0);
    root->addLayout(fields);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("collabStatus"));
    m_status->setWordWrap(true);
    // Keep its line so the buttons don't jump when a message appears.
    m_status->setMinimumHeight(m_status->fontMetrics().lineSpacing() + 2);
    root->addWidget(m_status);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addStretch(1);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("collabCancel"));
    cancel->setAutoDefault(false);
    buttons->addWidget(cancel);
    m_join = new QPushButton(tr("Join"), this);
    m_join->setObjectName(QStringLiteral("collabJoin"));
    makePrimary(m_join);
    // Enter is wired per field below; a default button would fire a second
    // join for the same keypress.
    m_join->setAutoDefault(false);
    buttons->addWidget(m_join);
    root->addLayout(buttons);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_join, &QPushButton::clicked, this, &CollabDialog::tryJoin);
    for (QLineEdit *edit : {m_name, m_address, m_codeEdit}) {
        connect(edit, &QLineEdit::returnPressed, this, &CollabDialog::tryJoin);
        connect(edit, &QLineEdit::textEdited, this, [this] {
            if (!m_busy) setStatus(QString());
        });
    }

    // Digits only, six at most — typed or pasted ("482 913" pastes fine).
    connect(m_codeEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        QString digits;
        for (const QChar c : text)
            if (c.isDigit() && c.unicode() < 128 && digits.size() < kCodeDigits) digits += c;
        if (digits == text) return;
        const int cursor = m_codeEdit->cursorPosition();
        const QSignalBlocker block(m_codeEdit);
        m_codeEdit->setText(digits);
        m_codeEdit->setCursorPosition(std::min<int>(cursor, int(digits.size())));
    });

    // Picking a show fills in its address; typing an address un-picks.
    connect(m_hosts, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (!item) return;
        m_address->setText(item->data(Qt::ToolTipRole).toString());
        m_addressTouched = false;
        if (!m_busy) setStatus(QString());
        if (m_codeEdit->text().isEmpty() && !m_name->text().trimmed().isEmpty()) m_codeEdit->setFocus();
    });
    connect(m_hosts, &QListWidget::itemDoubleClicked, this, [this] { m_codeEdit->setFocus(); });
    connect(m_address, &QLineEdit::textEdited, this, [this] {
        m_addressTouched = true;
        const QSignalBlocker block(m_hosts);
        m_hosts->setCurrentItem(nullptr);
        m_hosts->clearSelection();
    });

    refreshHostsEmpty();
}

void CollabDialog::refreshHostsEmpty()
{
    const bool any = m_hosts->count() > 0;
    m_hosts->setVisible(any);
    m_hostsEmpty->setVisible(!any);
}

void CollabDialog::setMyName(const QString &name)
{
    if (m_name) m_name->setText(name.trimmed());
}

QString CollabDialog::myName() const
{
    return m_name ? m_name->text().trimmed() : QString();
}

void CollabDialog::setHosts(const QVector<collab::DiscoveredHost> &hosts)
{
    if (!m_hosts) return;
    const auto &tk = Theme::tokens();
    const auto keyOf = [](const collab::DiscoveredHost &h) {
        return h.address.toString() + QLatin1Char('|') + QString::number(h.port);
    };

    // Beacons arrive every second. Nothing changed → touch nothing, so a
    // hover or a scroll position isn't thrown away under the user's mouse.
    QStringList now, before;
    for (const auto &h : hosts) now << keyOf(h) + QLatin1Char('|') + h.name + QLatin1Char('|') + h.show;
    for (int i = 0; i < m_hosts->count(); ++i) before << m_hosts->item(i)->data(Qt::UserRole + 3).toString();
    if (now == before) return;

    const QString selected = m_hosts->currentItem() ? m_hosts->currentItem()->data(kHostKeyRole).toString()
                                                    : QString();
    {
        const QSignalBlocker block(m_hosts);
        m_hosts->clear();
        for (int i = 0; i < hosts.size(); ++i) {
            const collab::DiscoveredHost &h = hosts[i];
            const QString where = addressText(h.address, h.port);
            auto *item = new QListWidgetItem(m_hosts);
            item->setData(kHostAddressRole, h.address.toString());
            item->setData(kHostPortRole, h.port);
            item->setData(kHostKeyRole, keyOf(h));
            item->setData(Qt::UserRole + 3, now[i]);
            item->setData(Qt::ToolTipRole, where);

            // Two lines: whose computer, then which show and where.
            auto *cell = new QWidget(m_hosts);
            cell->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            cell->setStyleSheet(QStringLiteral("background:transparent;"));
            auto *lay = new QVBoxLayout(cell);
            lay->setContentsMargins(12, 7, 12, 7);
            lay->setSpacing(1);
            auto *name = new QLabel(h.name.trimmed().isEmpty() ? where : h.name.trimmed(), cell);
            name->setObjectName(QStringLiteral("collabHostName"));
            name->setStyleSheet(QStringLiteral("font-weight:600;"));
            name->setMinimumWidth(0);
            name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            lay->addWidget(name);
            const QString show = h.show.trimmed().isEmpty() ? tr("Untitled show") : h.show.trimmed();
            auto *detail = new QLabel(QStringLiteral("%1  ·  %2").arg(show, where), cell);
            detail->setObjectName(QStringLiteral("collabHostDetail"));
            detail->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(tk.ink60.name()));
            detail->setMinimumWidth(0);
            detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            lay->addWidget(detail);
            item->setSizeHint(QSize(0, cell->sizeHint().height()));
            m_hosts->setItemWidget(item, cell);

            if (!selected.isEmpty() && keyOf(h) == selected) m_hosts->setCurrentItem(item);
        }
    }
    refreshHostsEmpty();

    // One show on the network and nothing typed: that's the one.
    if (hosts.size() == 1 && !m_hosts->currentItem() && !m_addressTouched
        && m_address->text().trimmed().isEmpty() && !m_busy) {
        m_hosts->setCurrentRow(0);
    }
}

void CollabDialog::tryJoin()
{
    if (m_mode != Mode::Join || m_busy) return;

    const QString name = myName();
    if (name.isEmpty()) {
        setStatus(tr("Type your name so the others can see who you are."), true);
        m_name->setFocus();
        return;
    }

    QString host;
    quint16 port = 0;
    // A picked show joins on exactly what its beacon said; a typed address
    // is parsed.
    QListWidgetItem *picked = m_addressTouched ? nullptr : m_hosts->currentItem();
    if (picked) {
        host = picked->data(kHostAddressRole).toString();
        port = quint16(picked->data(kHostPortRole).toUInt());
    } else {
        if (m_address->text().trimmed().isEmpty()) {
            setStatus(tr("Pick a show from the list, or type the host's address."), true);
            m_address->setFocus();
            return;
        }
        const ParsedAddress parsed = parseAddress(m_address->text());
        if (!parsed.ok) {
            setStatus(parsed.badPort ? tr("The port after the colon should be a number from 1 to 65535.")
                                     : tr("That address doesn't look right. Use a computer name or an IP "
                                          "address, e.g. 192.168.1.20."),
                      true);
            m_address->setFocus();
            return;
        }
        host = parsed.host;
        port = parsed.port;
    }

    const QString code = m_codeEdit->text();
    if (code.size() != kCodeDigits) {
        setStatus(tr("The code is 6 digits. It's on the host's screen."), true);
        m_codeEdit->setFocus();
        return;
    }

    emit joinRequested(host, port, name, code);
}

// ───────────────────────────── Both ─────────────────────────────

void CollabDialog::setStatus(const QString &text, bool error)
{
    const auto &tk = Theme::tokens();
    m_status->setText(text);
    m_status->setProperty("error", error && !text.isEmpty());
    m_status->setStyleSheet(QStringLiteral("color:%1;").arg((error ? tk.err : tk.ink60).name()));
    // Join keeps the line's space (no jumping buttons); Host has room to hide it.
    if (m_mode == Mode::Host) {
        m_status->setVisible(!text.isEmpty());
        fitHeight();
    }
}

void CollabDialog::setBusy(bool busy)
{
    m_busy = busy;
    if (m_mode == Mode::Host) {
        refreshHostView();
        return;
    }
    for (QWidget *w : {static_cast<QWidget *>(m_name), static_cast<QWidget *>(m_hosts),
                       static_cast<QWidget *>(m_address), static_cast<QWidget *>(m_codeEdit),
                       static_cast<QWidget *>(m_join)})
        w->setEnabled(!busy);
    m_join->setText(busy ? tr("Joining…") : tr("Join"));
}

} // namespace quewi::ui
