#include "ContainersPage.h"
#include "ProcessRunner.h"
#include "Settings.h"
#include "widgets/OutputPanel.h"

#include <QAbstractItemView>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QRegularExpression>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>

#include <pwd.h>
#include <unistd.h>

namespace {

struct Preset
{
    QString label;
    QString image;
    QString name;
};

// One dialog for both Docker and Distrobox creation.
class CreateContainerDialog : public QDialog
{
public:
    CreateContainerDialog(bool docker, QWidget *parent)
        : QDialog(parent)
        , m_docker(docker)
    {
        setWindowTitle(docker ? QStringLiteral("Create Docker Container")
                              : QStringLiteral("Create Distrobox Container"));
        setModal(true);

        if (docker) {
            m_presets = {
                {QStringLiteral("Ubuntu"), QStringLiteral("ubuntu:latest"), QStringLiteral("ubuntu")},
                {QStringLiteral("Fedora"), QStringLiteral("fedora:latest"), QStringLiteral("fedora")},
                {QStringLiteral("Debian"), QStringLiteral("debian:latest"), QStringLiteral("debian")},
                {QStringLiteral("Alpine"), QStringLiteral("alpine:latest"), QStringLiteral("alpine")},
                {QStringLiteral("Nginx"), QStringLiteral("nginx:latest"), QStringLiteral("nginx")},
                {QStringLiteral("PostgreSQL"), QStringLiteral("postgres:latest"), QStringLiteral("postgres")},
                {QStringLiteral("Redis"), QStringLiteral("redis:latest"), QStringLiteral("redis")},
                {QStringLiteral("Python"), QStringLiteral("python:latest"), QStringLiteral("python")},
                {QStringLiteral("Node.js"), QStringLiteral("node:latest"), QStringLiteral("node")},
            };
        } else {
            m_presets = {
                {QStringLiteral("Fedora"), QStringLiteral("registry.fedoraproject.org/fedora-toolbox:latest"), QStringLiteral("fedora")},
                {QStringLiteral("Ubuntu"), QStringLiteral("quay.io/toolbx/ubuntu-toolbox:latest"), QStringLiteral("ubuntu")},
                {QStringLiteral("Debian"), QStringLiteral("debian:latest"), QStringLiteral("debian")},
                {QStringLiteral("Arch Linux"), QStringLiteral("quay.io/toolbx/arch-toolbox:latest"), QStringLiteral("arch")},
                {QStringLiteral("Alpine"), QStringLiteral("alpine:latest"), QStringLiteral("alpine")},
                {QStringLiteral("openSUSE Tumbleweed"), QStringLiteral("registry.opensuse.org/opensuse/distrobox:latest"), QStringLiteral("opensuse")},
            };
        }

        m_preset = new QComboBox(this);
        for (const Preset &p : m_presets)
            m_preset->addItem(p.label);
        m_preset->addItem(QStringLiteral("Custom image"));

        m_name = new QLineEdit(this);
        m_image = new QLineEdit(this);
        m_image->setPlaceholderText(QStringLiteral("Image, for example fedora:latest"));

        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
        form->addRow(QStringLiteral("Preset:"), m_preset);
        form->addRow(QStringLiteral("Name:"), m_name);
        form->addRow(QStringLiteral("Image:"), m_image);

        if (docker) {
            m_ports = new QLineEdit(this);
            m_ports->setPlaceholderText(QStringLiteral("Optional, for example 8080:80"));
            form->addRow(QStringLiteral("Ports:"), m_ports);
            m_start = new QCheckBox(QStringLiteral("Start container after creating"), this);
            form->addRow(QString(), m_start);
            connect(m_ports, &QLineEdit::textChanged, this, [this]() { updateButtons(); });
        }

        m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        m_buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Create"));
        connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

        auto *lay = new QVBoxLayout(this);
        lay->addLayout(form);
        lay->addWidget(m_buttons);

        connect(m_preset, &QComboBox::currentIndexChanged, this, [this](int) { applyPreset(); });
        connect(m_name, &QLineEdit::textEdited, this, [this]() {
            m_nameEdited = true;
            updateButtons();
        });
        connect(m_image, &QLineEdit::textChanged, this, [this]() { updateButtons(); });

        applyPreset();
        resize(420, sizeHint().height());
    }

    QString containerName() const { return m_name->text().trimmed(); }
    QString image() const { return m_image->text().trimmed(); }
    bool startAfterCreate() const { return m_start && m_start->isChecked(); }

    QStringList portMappings() const
    {
        if (!m_ports)
            return {};
        QString text = m_ports->text().trimmed();
        text.replace(QLatin1Char(','), QLatin1Char(' '));
        return text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    }

private:
    void applyPreset()
    {
        const int idx = m_preset->currentIndex();
        if (idx >= 0 && idx < m_presets.size()) {
            const Preset &p = m_presets.at(idx);
            m_image->setText(p.image);
            if (!m_nameEdited)
                m_name->setText(p.name);
        } else {
            // Custom image: let the user type their own.
            m_image->clear();
            m_image->setFocus();
        }
        updateButtons();
    }

    static bool validPorts(const QStringList &ports)
    {
        static const QRegularExpression re(QStringLiteral(
            "^(?:(?:\\d{1,3}\\.){3}\\d{1,3}:)?(?:\\d{1,5}(?:-\\d{1,5})?:)?\\d{1,5}(?:-\\d{1,5})?(?:/(?:tcp|udp|sctp))?$"));
        for (const QString &p : ports) {
            if (!re.match(p).hasMatch())
                return false;
        }
        return true;
    }

    void updateButtons()
    {
        const bool ok = !containerName().isEmpty() && !image().isEmpty()
                        && validPorts(portMappings());
        m_buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
    }

    bool m_docker = false;
    QList<Preset> m_presets;
    QComboBox *m_preset = nullptr;
    QLineEdit *m_name = nullptr;
    QLineEdit *m_image = nullptr;
    QLineEdit *m_ports = nullptr;
    QCheckBox *m_start = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
    bool m_nameEdited = false;
};

} // namespace

namespace {

QString currentUserName()
{
    if (const struct passwd *pw = getpwuid(geteuid())) {
        if (pw->pw_name && *pw->pw_name)
            return QString::fromLocal8Bit(pw->pw_name);
    }
    return qEnvironmentVariable("USER");
}

// Runs as root through pkexec. $1 is the user name, passed as a positional
// argument so it is never parsed by the shell.
QString dockerAccessScript(bool installFirst)
{
    QString script;
    if (installFirst)
        script += QStringLiteral("dnf install --assumeyes docker || exit 1\n");
    script += QStringLiteral(
        "user=$1\n"
        "[ -n \"$user\" ] || { echo 'No user name given.' >&2; exit 1; }\n"
        "groupadd -f docker || exit 1\n"
        "usermod -aG docker \"$user\" || exit 1\n"
        // docker.socket refuses to start while the docker group is missing,
        // and a failed socket blocks docker.service, so reset and start both.
        "systemctl reset-failed docker.socket docker.service >/dev/null 2>&1\n"
        "systemctl enable docker.socket docker.service >/dev/null 2>&1\n"
        "systemctl start docker.socket || exit 1\n"
        "systemctl start docker.service || exit 1\n"
        "i=0\n"
        "while [ ! -S /var/run/docker.sock ] && [ $i -lt 10 ]; do sleep 1; i=$((i+1)); done\n"
        "[ -S /var/run/docker.sock ] || { echo 'Docker socket did not appear.' >&2; exit 1; }\n"
        // Group membership only applies after the next login, so grant this
        // user access to the socket directly for the current session.
        "if ! command -v setfacl >/dev/null 2>&1; then\n"
        "  dnf install --assumeyes acl >/dev/null 2>&1\n"
        "fi\n"
        "if command -v setfacl >/dev/null 2>&1; then\n"
        "  setfacl -m \"u:$user:rw\" /var/run/docker.sock || exit 1\n"
        "else\n"
        "  echo 'setfacl is not available. Log out and back in to use Docker.' >&2\n"
        "fi\n"
        "exit 0\n");
    return script;
}

bool isDockerAccessError(const QString &text)
{
    const QString t = text.toLower();
    if (t.contains(QLatin1String("permission denied")) && t.contains(QLatin1String("docker.sock")))
        return true;
    if (t.contains(QLatin1String("cannot connect to the docker daemon")))
        return true;
    if (t.contains(QLatin1String("is the docker daemon running")))
        return true;
    return false;
}

} // namespace

ContainersPage::ContainersPage(QWidget *parent)
    : QWidget(parent)
{
    m_runner = new ProcessRunner(this);
    connect(m_runner, &ProcessRunner::outputReceived, this, &ContainersPage::onOutput);
    connect(m_runner, &ProcessRunner::finished, this, &ContainersPage::onFinished);
    connect(m_runner, &ProcessRunner::failedToStart, this, [this](const QString &e) {
        m_output->append(QStringLiteral("Failed to start: %1\n").arg(e));
        m_output->expand();
        setBusy(false);
    });

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 20, 20, 20);
    root->setSpacing(8);

    auto *title = new QLabel(QStringLiteral("Containers"), this);
    title->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: 600;"));
    root->addWidget(title);

    m_tabs = new QTabWidget(this);
    buildDockerTab();
    buildDistroboxTab();
    buildFlatpakTab();
    root->addWidget(m_tabs, 1);

    m_output = new OutputPanel(this);
    root->addWidget(m_output);
    connect(m_output, &OutputPanel::cancelRequested, this, [this]() {
        m_runner->cancel();
        setBusy(false);
    });

    refreshAll();
}

bool ContainersPage::toolExists(const QString &name) const
{
    return !QStandardPaths::findExecutable(name).isEmpty();
}

void ContainersPage::buildDockerTab()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 8, 0, 0);
    lay->setSpacing(8);

    m_dockerEmpty = new QWidget(page);
    auto *emptyLay = new QHBoxLayout(m_dockerEmpty);
    emptyLay->setContentsMargins(0, 0, 0, 0);
    auto *emptyLbl = new QLabel(QStringLiteral("Docker not installed."), m_dockerEmpty);
    emptyLbl->setStyleSheet(QStringLiteral("color: gray;"));
    emptyLay->addWidget(emptyLbl);
    auto *installBtn = new QPushButton(QStringLiteral("Install"), m_dockerEmpty);
    connect(installBtn, &QPushButton::clicked, this, &ContainersPage::installDocker);
    emptyLay->addWidget(installBtn);
    emptyLay->addStretch(1);
    lay->addWidget(m_dockerEmpty);

    m_dockerTable = new QTableWidget(0, 3, page);
    m_dockerTable->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Status"), QStringLiteral("Image")});
    m_dockerTable->horizontalHeader()->setStretchLastSection(false);
    m_dockerTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_dockerTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_dockerTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_dockerTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_dockerTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_dockerTable->setAlternatingRowColors(true);
    m_dockerTable->verticalHeader()->setVisible(false);
    m_dockerTable->setShowGrid(false);
    lay->addWidget(m_dockerTable, 1);

    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    auto *start = new QPushButton(QStringLiteral("Start"), page);
    auto *stop = new QPushButton(QStringLiteral("Stop"), page);
    auto *remove = new QPushButton(QStringLiteral("Remove"), page);
    connect(start, &QPushButton::clicked, this, &ContainersPage::dockerStart);
    connect(stop, &QPushButton::clicked, this, &ContainersPage::dockerStop);
    connect(remove, &QPushButton::clicked, this, &ContainersPage::dockerRemove);
    auto *more = new QToolButton(page);
    more->setText(QStringLiteral("More"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(more);
    menu->addAction(QStringLiteral("Pull"), this, &ContainersPage::dockerPull);
    menu->addAction(QStringLiteral("Logs"), this, &ContainersPage::dockerLogs);
    menu->addAction(QStringLiteral("Restart"), this, &ContainersPage::dockerRestart);
    menu->addAction(QStringLiteral("Refresh"), this, &ContainersPage::refreshDocker);
    more->setMenu(menu);
    auto *create = new QPushButton(QStringLiteral("Create"), page);
    connect(create, &QPushButton::clicked, this, &ContainersPage::dockerCreate);
    row->addWidget(create);
    row->addWidget(start);
    row->addWidget(stop);
    row->addWidget(remove);
    row->addWidget(more);
    row->addStretch(1);
    lay->addLayout(row);

    m_dockerHint = new QLabel(page); // kept for compatibility; unused visually
    m_dockerHint->hide();

    m_tabs->addTab(page, QStringLiteral("Docker"));
}

void ContainersPage::buildDistroboxTab()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 8, 0, 0);
    lay->setSpacing(8);

    m_distroEmpty = new QWidget(page);
    auto *emptyLay = new QHBoxLayout(m_distroEmpty);
    emptyLay->setContentsMargins(0, 0, 0, 0);
    auto *emptyLbl = new QLabel(QStringLiteral("Distrobox not installed."), m_distroEmpty);
    emptyLbl->setStyleSheet(QStringLiteral("color: gray;"));
    emptyLay->addWidget(emptyLbl);
    auto *installBtn = new QPushButton(QStringLiteral("Install"), m_distroEmpty);
    connect(installBtn, &QPushButton::clicked, this, &ContainersPage::installDistrobox);
    emptyLay->addWidget(installBtn);
    emptyLay->addStretch(1);
    lay->addWidget(m_distroEmpty);

    m_distroTable = new QTableWidget(0, 4, page);
    m_distroTable->setHorizontalHeaderLabels({QStringLiteral("ID"), QStringLiteral("Name"), QStringLiteral("Status"), QStringLiteral("Image")});
    m_distroTable->horizontalHeader()->setStretchLastSection(false);
    m_distroTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_distroTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_distroTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_distroTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_distroTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_distroTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_distroTable->setAlternatingRowColors(true);
    m_distroTable->verticalHeader()->setVisible(false);
    m_distroTable->setShowGrid(false);
    lay->addWidget(m_distroTable, 1);

    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    auto *enter = new QPushButton(QStringLiteral("Enter"), page);
    auto *stop = new QPushButton(QStringLiteral("Stop"), page);
    auto *remove = new QPushButton(QStringLiteral("Delete"), page);
    connect(enter, &QPushButton::clicked, this, &ContainersPage::distroEnter);
    connect(stop, &QPushButton::clicked, this, &ContainersPage::distroStop);
    connect(remove, &QPushButton::clicked, this, &ContainersPage::distroRemove);
    auto *more = new QToolButton(page);
    more->setText(QStringLiteral("More"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(more);
    menu->addAction(QStringLiteral("Export"), this, &ContainersPage::distroExport);
    menu->addAction(QStringLiteral("Refresh"), this, &ContainersPage::refreshDistrobox);
    more->setMenu(menu);
    auto *create = new QPushButton(QStringLiteral("Create"), page);
    connect(create, &QPushButton::clicked, this, &ContainersPage::distroCreate);
    row->addWidget(create);
    row->addWidget(enter);
    row->addWidget(stop);
    row->addWidget(remove);
    row->addWidget(more);
    row->addStretch(1);
    lay->addLayout(row);

    m_distroHint = new QLabel(page);
    m_distroHint->hide();

    m_tabs->addTab(page, QStringLiteral("Distrobox"));
}

void ContainersPage::buildFlatpakTab()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 8, 0, 0);
    lay->setSpacing(8);

    m_flatpakHint = new QLabel(page);
    m_flatpakHint->setWordWrap(true);
    m_flatpakHint->setStyleSheet(QStringLiteral("color: gray;"));
    lay->addWidget(m_flatpakHint);

    m_flatpakTable = new QTableWidget(0, 3, page);
    m_flatpakTable->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Application ID"), QStringLiteral("Version")});
    m_flatpakTable->horizontalHeader()->setStretchLastSection(false);
    m_flatpakTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_flatpakTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_flatpakTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_flatpakTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_flatpakTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_flatpakTable->setAlternatingRowColors(true);
    m_flatpakTable->verticalHeader()->setVisible(false);
    m_flatpakTable->setShowGrid(false);
    lay->addWidget(m_flatpakTable, 1);

    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    auto *install = new QPushButton(QStringLiteral("Install"), page);
    auto *uninstall = new QPushButton(QStringLiteral("Uninstall"), page);
    connect(install, &QPushButton::clicked, this, &ContainersPage::flatpakInstall);
    connect(uninstall, &QPushButton::clicked, this, &ContainersPage::flatpakUninstall);
    auto *more = new QToolButton(page);
    more->setText(QStringLiteral("More"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(more);
    menu->addAction(QStringLiteral("Refresh"), this, &ContainersPage::refreshFlatpak);
    more->setMenu(menu);
    row->addWidget(install);
    row->addWidget(uninstall);
    row->addWidget(more);
    row->addStretch(1);
    lay->addLayout(row);

    m_tabs->addTab(page, QStringLiteral("Flatpak"));
}

void ContainersPage::refreshAll()
{
    refreshDocker();
}

void ContainersPage::setBusy(bool busy)
{
    m_output->setBusy(busy);
}

QString ContainersPage::selectedDockerName() const
{
    const int row = m_dockerTable->currentRow();
    if (row < 0) return {};
    auto *it = m_dockerTable->item(row, 0);
    return it ? it->text() : QString();
}

QString ContainersPage::selectedDistroName() const
{
    const int row = m_distroTable->currentRow();
    if (row < 0) return {};
    auto *it = m_distroTable->item(row, 1);
    return it ? it->text() : QString();
}

QString ContainersPage::selectedFlatpakId() const
{
    const int row = m_flatpakTable->currentRow();
    if (row < 0) return {};
    auto *it = m_flatpakTable->item(row, 1);
    return it ? it->text() : QString();
}

void ContainersPage::runDocker(const QStringList &args)
{
    m_lastDockerArgs = args;
    m_dockerCommandActive = true;
    m_dockerSetupTried = false;
    m_errBuffer.clear();
    m_runner->start(QStringLiteral("docker"), args);
}

void ContainersPage::startDockerAccessSetup(bool installFirst)
{
    m_dockerSetupTried = true;
    m_modeBeforeSetup = m_mode;
    m_mode = Mode::DockerSetup;
    m_output->expand();
    m_output->append(installFirst ? QStringLiteral("Installing Docker and setting up access...") + QLatin1Char('\n')
                                  : QStringLiteral("Setting up Docker access...") + QLatin1Char('\n'));
    setBusy(true);
    emit activity(QStringLiteral("Set up Docker access"));
    m_runner->startPkexec({QStringLiteral("/bin/sh"), QStringLiteral("-c"), dockerAccessScript(installFirst),
                           QStringLiteral("oreon-system-manager"), currentUserName()});
}

void ContainersPage::refreshDocker()
{
    const bool has = toolExists(QStringLiteral("docker"));
    m_dockerEmpty->setVisible(!has);
    m_dockerTable->setVisible(has);
    if (!has) {
        refreshDistrobox();
        return;
    }
    if (m_runner->isRunning())
        m_runner->cancel();
    m_buffer.clear();
    m_errBuffer.clear();
    m_mode = Mode::DockerList;
    m_dockerTable->setRowCount(0);
    m_output->collapse();
    setBusy(true);
    m_lastDockerArgs = {QStringLiteral("ps"), QStringLiteral("-a"),
                        QStringLiteral("--format"), QStringLiteral("{{.Names}}\t{{.Status}}\t{{.Image}}")};
    m_dockerSetupTried = false;
    m_dockerCommandActive = true;
    m_runner->start(QStringLiteral("docker"),
                    {QStringLiteral("ps"), QStringLiteral("-a"),
                     QStringLiteral("--format"), QStringLiteral("{{.Names}}\t{{.Status}}\t{{.Image}}")});
}

void ContainersPage::refreshDistrobox()
{
    const bool has = toolExists(QStringLiteral("distrobox"));
    m_distroEmpty->setVisible(!has);
    m_distroTable->setVisible(has);
    if (!has) {
        refreshFlatpak();
        return;
    }
    if (m_runner->isRunning())
        m_runner->cancel();
    m_buffer.clear();
    m_mode = Mode::DistroList;
    m_distroTable->setRowCount(0);
    m_output->collapse();
    setBusy(true);
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("distrobox"), {QStringLiteral("list")});
}

void ContainersPage::refreshFlatpak()
{
    const bool has = toolExists(QStringLiteral("flatpak"));
    m_flatpakHint->setText(has ? QString()
                               : QStringLiteral("Flatpak is not installed."));
    m_flatpakHint->setVisible(!has);
    m_flatpakTable->setEnabled(has);
    if (!has) {
        setBusy(false);
        return;
    }
    if (m_runner->isRunning())
        m_runner->cancel();
    m_buffer.clear();
    m_mode = Mode::FlatpakList;
    m_flatpakTable->setRowCount(0);
    m_output->collapse();
    setBusy(true);
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("flatpak"),
                    {QStringLiteral("list"), QStringLiteral("--app"),
                     QStringLiteral("--columns=name,application,version")});
}

void ContainersPage::installDocker()
{
    m_mode = Mode::Action;
    m_output->clear();
    m_output->expand();
    setBusy(true);
    emit activity(QStringLiteral("Install docker"));
    m_modeBeforeSetup = Mode::Action;
    m_mode = Mode::DockerSetup;
    m_dockerSetupTried = true;
    m_lastDockerArgs.clear();
    m_runner->startPkexec({QStringLiteral("/bin/sh"), QStringLiteral("-c"), dockerAccessScript(true),
                           QStringLiteral("oreon-system-manager"), currentUserName()});
}

void ContainersPage::installDistrobox()
{
    m_mode = Mode::Action;
    m_output->clear();
    m_output->expand();
    setBusy(true);
    emit activity(QStringLiteral("Install distrobox"));
    m_dockerCommandActive = false;
    m_runner->startPkexec({QStringLiteral("dnf"), QStringLiteral("install"), QStringLiteral("--assumeyes"),
                           QStringLiteral("distrobox")});
}

void ContainersPage::dockerStart()
{
    const QString n = selectedDockerName();
    if (n.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("docker start %1").arg(n));
    runDocker({QStringLiteral("start"), n});
}
void ContainersPage::dockerStop()
{
    const QString n = selectedDockerName();
    if (n.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("docker stop %1").arg(n));
    runDocker({QStringLiteral("stop"), n});
}
void ContainersPage::dockerRestart()
{
    const QString n = selectedDockerName();
    if (n.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    runDocker({QStringLiteral("restart"), n});
}
void ContainersPage::dockerRemove()
{
    const QString n = selectedDockerName();
    if (n.isEmpty()) return;
    if (Settings::instance().confirmBeforeRemove()) {
        if (QMessageBox::question(this, QStringLiteral("Remove container"),
                QStringLiteral("Remove container '%1'?").arg(n)) != QMessageBox::Yes)
            return;
    }
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("docker rm %1").arg(n));
    runDocker({QStringLiteral("rm"), QStringLiteral("-f"), n});
}
void ContainersPage::dockerCreate()
{
    CreateContainerDialog dlg(true, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString name = dlg.containerName();
    const QString image = dlg.image();
    if (name.isEmpty() || image.isEmpty())
        return;

    QStringList args;
    if (dlg.startAfterCreate())
        args << QStringLiteral("run") << QStringLiteral("-d");
    else
        args << QStringLiteral("create");
    args << QStringLiteral("--name") << name;
    for (const QString &port : dlg.portMappings())
        args << QStringLiteral("-p") << port;
    args << image;

    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("docker create %1").arg(name));
    runDocker(args);
}
void ContainersPage::dockerPull()
{
    bool ok = false;
    const QString image = QInputDialog::getText(this, QStringLiteral("Pull image"),
        QStringLiteral("Image:"), QLineEdit::Normal, QStringLiteral("fedora:latest"), &ok).trimmed();
    if (!ok || image.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("docker pull %1").arg(image));
    runDocker({QStringLiteral("pull"), image});
}
void ContainersPage::dockerLogs()
{
    const QString n = selectedDockerName();
    if (n.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    runDocker({QStringLiteral("logs"), QStringLiteral("--tail"), QStringLiteral("200"), n});
}

void ContainersPage::distroCreate()
{
    CreateContainerDialog dlg(false, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString name = dlg.containerName();
    const QString image = dlg.image();
    if (name.isEmpty() || image.isEmpty())
        return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("distrobox create %1").arg(name));
    // --yes answers the image download prompt, which otherwise waits on stdin.
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("distrobox"), {QStringLiteral("create"), QStringLiteral("--yes"),
                                                 QStringLiteral("-n"), name, QStringLiteral("-i"), image});
}
void ContainersPage::distroEnter()
{
    const QString n = selectedDistroName();
    if (n.isEmpty()) return;
    QString term = Settings::instance().terminalCommand();
    if (QStandardPaths::findExecutable(term).isEmpty()) {
        for (const QString &c : {QStringLiteral("konsole"), QStringLiteral("gnome-terminal"), QStringLiteral("xterm")}) {
            if (!QStandardPaths::findExecutable(c).isEmpty()) { term = c; break; }
        }
    }
    if (QStandardPaths::findExecutable(term).isEmpty()) {
        m_output->expand();
        m_output->append(QStringLiteral("No terminal found. Set one in Settings.\n"));
        return;
    }
    QStringList args;
    if (term.contains(QLatin1String("gnome-terminal")))
        args << QStringLiteral("--") << QStringLiteral("distrobox") << QStringLiteral("enter") << n;
    else if (term.contains(QLatin1String("konsole")))
        args << QStringLiteral("-e") << QStringLiteral("distrobox") << QStringLiteral("enter") << n;
    else
        args << QStringLiteral("-e") << QStringLiteral("distrobox enter ") + n;
    QProcess::startDetached(term, args);
    emit activity(QStringLiteral("Opened terminal for %1").arg(n));
}
void ContainersPage::distroStop()
{
    const QString n = selectedDistroName();
    if (n.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("distrobox"), {QStringLiteral("stop"), n});
}
void ContainersPage::distroRemove()
{
    const QString n = selectedDistroName();
    if (n.isEmpty()) return;
    if (Settings::instance().confirmBeforeRemove()) {
        if (QMessageBox::question(this, QStringLiteral("Remove Distrobox"),
                QStringLiteral("Remove '%1'?").arg(n)) != QMessageBox::Yes)
            return;
    }
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("distrobox rm %1").arg(n));
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("distrobox"), {QStringLiteral("rm"), QStringLiteral("-f"), n});
}
void ContainersPage::distroExport()
{
    const QString n = selectedDistroName();
    if (n.isEmpty()) return;
    bool ok = false;
    const QString app = QInputDialog::getText(this, QStringLiteral("Export app"),
        QStringLiteral("App binary name inside the box:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || app.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("distrobox"),
                    {QStringLiteral("enter"), n, QStringLiteral("--"),
                     QStringLiteral("distrobox-export"), QStringLiteral("--app"), app});
}

void ContainersPage::flatpakInstall()
{
    bool ok = false;
    const QString app = QInputDialog::getText(this, QStringLiteral("Install Flatpak"),
        QStringLiteral("Application ID:"), QLineEdit::Normal, QStringLiteral("org.mozilla.firefox"), &ok).trimmed();
    if (!ok || app.isEmpty()) return;
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    emit activity(QStringLiteral("flatpak install %1").arg(app));
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("flatpak"),
                    {QStringLiteral("install"), QStringLiteral("-y"), QStringLiteral("flathub"), app});
}
void ContainersPage::flatpakUninstall()
{
    const QString id = selectedFlatpakId();
    if (id.isEmpty()) return;
    if (Settings::instance().confirmBeforeRemove()) {
        if (QMessageBox::question(this, QStringLiteral("Uninstall Flatpak"),
                QStringLiteral("Uninstall '%1'?").arg(id)) != QMessageBox::Yes)
            return;
    }
    m_mode = Mode::Action; m_output->clear(); m_output->expand(); setBusy(true);
    m_dockerCommandActive = false;
    m_runner->start(QStringLiteral("flatpak"), {QStringLiteral("uninstall"), QStringLiteral("-y"), id});
}

void ContainersPage::onOutput(const QString &text, bool isStdout)
{
    if (!isStdout)
        m_errBuffer += text;
    if (m_mode == Mode::DockerList || m_mode == Mode::DistroList || m_mode == Mode::FlatpakList) {
        if (isStdout)
            m_buffer += text;
        if (m_output->isExpanded())
            m_output->append(text);
        return;
    }
    m_output->append(text);
}

void ContainersPage::onFinished(int code, QProcess::ExitStatus st)
{
    if (m_mode == Mode::DockerSetup) {
        m_output->append(ProcessRunner::formatResult(code, st));
        if (code == 0) {
            m_dockerAutoSetupBlocked = false;
            if (!m_lastDockerArgs.isEmpty()) {
                m_mode = m_modeBeforeSetup;
                if (m_mode == Mode::DockerList) {
                    m_buffer.clear();
                    m_dockerTable->setRowCount(0);
                }
                m_errBuffer.clear();
                setBusy(true);
                m_runner->start(QStringLiteral("docker"), m_lastDockerArgs);
                return;
            }
            setBusy(false);
            m_mode = Mode::Idle;
            refreshAll();
            return;
        }
        if (code == 126 || code == 127)
            m_output->append(QStringLiteral("Docker access setup was cancelled.") + QLatin1Char('\n'));
        else
            m_output->append(QStringLiteral("Docker access setup failed.") + QLatin1Char('\n'));
        m_dockerAutoSetupBlocked = true;
        setBusy(false);
        if (m_modeBeforeSetup == Mode::DockerList) {
            m_mode = Mode::DockerList;
            refreshDistrobox();
            return;
        }
        m_mode = Mode::Idle;
        return;
    }

    if (m_mode == Mode::DockerList) {
        if (code != 0 && !m_dockerSetupTried && !m_dockerAutoSetupBlocked
            && isDockerAccessError(m_errBuffer + m_buffer)) {
            startDockerAccessSetup(false);
            return;
        }
        for (const QString &line : ProcessRunner::parseDockerPsOutput(m_buffer)) {
            const QStringList p = line.split(QLatin1Char('\t'));
            const int row = m_dockerTable->rowCount();
            m_dockerTable->insertRow(row);
            m_dockerTable->setItem(row, 0, new QTableWidgetItem(p.value(0)));
            m_dockerTable->setItem(row, 1, new QTableWidgetItem(p.value(1)));
            m_dockerTable->setItem(row, 2, new QTableWidgetItem(p.value(2)));
        }
        setBusy(false);
        refreshDistrobox();
        return;
    }
    if (m_mode == Mode::DistroList) {
        for (const QString &line : ProcessRunner::parseDistroboxListOutput(m_buffer)) {
            QStringList p;
            if (line.contains(QLatin1Char('|'))) {
                for (const QString &part : line.split(QLatin1Char('|')))
                    p << part.trimmed();
            } else {
                p = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            }
            const int row = m_distroTable->rowCount();
            m_distroTable->insertRow(row);
            m_distroTable->setItem(row, 0, new QTableWidgetItem(p.value(0)));
            m_distroTable->setItem(row, 1, new QTableWidgetItem(p.value(1)));
            m_distroTable->setItem(row, 2, new QTableWidgetItem(p.value(2)));
            m_distroTable->setItem(row, 3, new QTableWidgetItem(p.value(3)));
        }
        setBusy(false);
        refreshFlatpak();
        return;
    }
    if (m_mode == Mode::FlatpakList) {
        for (const QString &raw : m_buffer.split(QLatin1Char('\n'))) {
            const QString line = raw.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1String("Name")))
                continue;
            QStringList p = line.split(QRegularExpression(QStringLiteral("\\s{2,}")));
            if (p.size() < 2)
                p = line.split(QLatin1Char('\t'), Qt::SkipEmptyParts);
            if (p.size() < 2)
                continue;
            const int row = m_flatpakTable->rowCount();
            m_flatpakTable->insertRow(row);
            m_flatpakTable->setItem(row, 0, new QTableWidgetItem(p.value(0)));
            m_flatpakTable->setItem(row, 1, new QTableWidgetItem(p.value(1)));
            m_flatpakTable->setItem(row, 2, new QTableWidgetItem(p.value(2)));
        }
        setBusy(false);
        m_mode = Mode::Idle;
        return;
    }
    if (code != 0 && m_mode == Mode::Action && !m_dockerSetupTried
        && m_dockerCommandActive && isDockerAccessError(m_errBuffer)) {
        startDockerAccessSetup(false);
        return;
    }
    m_output->append(ProcessRunner::formatResult(code, st));
    setBusy(false);
    m_mode = Mode::Idle;
    m_lastDockerArgs.clear();
    if (code == 0)
        refreshAll();
}
