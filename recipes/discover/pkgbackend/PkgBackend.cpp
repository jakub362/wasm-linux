#include "PkgBackend.h"

#include <QDir>
#include <QFile>
#include <QTextStream>
#include <Transaction/AddonList.h>
#include <resources/SourcesModel.h>

AbstractResourcesBackend *wlCreatePkgBackend(QObject *parent)
{
    return new PkgBackend(parent);
}

QString PkgBackend::root()
{
    return qEnvironmentVariable("PKG_ROOT");
}

QString PkgBackend::installedVersion(const QString &name) const
{
    QFile f(root() + QLatin1String("/var/lib/pkg/installed/") + name);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.readLine()).trimmed();
}

PkgResource::PkgResource(const QString &name, const QString &version, quint64 size, const QString &desc, const QString &deps, PkgBackend *parent)
    : AbstractResource(parent)
    , m_name(name)
    , m_version(version)
    , m_desc(desc)
    , m_deps(deps)
    , m_installed(parent->installedVersion(name))
    , m_size(size)
{
}

QString PkgResource::longDescription()
{
    QString d = m_desc;
    if (!m_deps.isEmpty()) {
        d += QLatin1String("\n\nDepends on: ") + QString(m_deps).replace(QLatin1Char(','), QLatin1String(", "));
    }
    return d;
}

AbstractResource::State PkgResource::state()
{
    if (m_installed.isEmpty()) {
        return None;
    }
    return m_installed == m_version ? Installed : Upgradeable;
}

void PkgResource::refresh(const QString &version, quint64 size, const QString &desc, const QString &deps)
{
    m_version = version;
    m_size = size;
    m_desc = desc;
    m_deps = deps;
}

void PkgResource::setInstalled(const QString &version)
{
    m_installed = version;
    Q_EMIT stateChanged();
}

PkgTransaction::PkgTransaction(PkgResource *res, Role role)
    : Transaction(res, role, {})
    , m_res(res)
    , m_proc(new QProcess(this))
{
    setCancellable(true);
    setStatus(DownloadingStatus);
    setProgress(10);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_proc, &QProcess::readyRead, this, [this] {
        m_out += m_proc->readAll();
        setProgress(qMin(90, progress() + 5));
    });
    connect(m_proc, &QProcess::finished, this, &PkgTransaction::finished);
    const QString verb = role == RemoveRole ? QStringLiteral("remove") : QStringLiteral("install");
    m_proc->start(QStringLiteral("/usr/bin/pkg"), {verb, res->packageName()});
}

void PkgTransaction::cancel()
{
    m_proc->kill();
    setStatus(CancelledStatus);
}

void PkgTransaction::finished(int code, QProcess::ExitStatus status)
{
    if (status == QProcess::NormalExit && code == 0) {
        auto *b = qobject_cast<PkgBackend *>(m_res->backend());
        m_res->setInstalled(role() == RemoveRole ? QString() : b->installedVersion(m_res->packageName()));
        setProgress(100);
        setStatus(DoneStatus);
    } else {
        Q_EMIT passiveMessage(QString::fromUtf8(m_out).right(400));
        setStatus(DoneWithErrorStatus);
    }
    deleteLater();
}

PkgBackend::PkgBackend(QObject *parent)
    : AbstractResourcesBackend(parent)
    , m_updater(new StandardBackendUpdater(this))
{
    setName(QStringLiteral("pkg-backend"));
    connect(m_updater, &StandardBackendUpdater::updatesCountChanged, this, &PkgBackend::updatesCountChanged);
    reload();
}

void PkgBackend::reload()
{
    QFile f(root() + QLatin1String("/var/lib/pkg/repo/INDEX"));
    if (!f.open(QIODevice::ReadOnly)) {
        return;
    }
    // name|version|mode|size|file|depends|description
    while (!f.atEnd()) {
        const QStringList p = QString::fromUtf8(f.readLine()).trimmed().split(QLatin1Char('|'));
        if (p.size() < 7 || p[0].isEmpty()) {
            continue;
        }
        auto *res = m_resources.value(p[0]);
        if (res) {
            res->refresh(p[1], p[3].toULongLong(), p[6], p[5]);
        } else {
            res = new PkgResource(p[0], p[1], p[3].toULongLong(), p[6], p[5], this);
            m_resources.insert(p[0], res);
            connect(res, &PkgResource::stateChanged, this, &PkgBackend::updatesCountChanged);
        }
    }
    Q_EMIT contentsChanged();
}

ResultsStream *PkgBackend::search(const AbstractResourcesBackend::Filters &filter)
{
    QVector<StreamResult> ret;
    if (!filter.resourceUrl.isEmpty()) {
        if (filter.resourceUrl.scheme() == QLatin1String("pkg")) {
            if (auto *r = m_resources.value(filter.resourceUrl.host())) {
                ret += r;
            }
        }
        return new ResultsStream(QStringLiteral("PkgStream-url"), ret);
    }
    for (PkgResource *r : std::as_const(m_resources)) {
        if (r->state() < filter.state) {
            continue;
        }
        if (filter.search.isEmpty() || r->name().contains(filter.search, Qt::CaseInsensitive) || r->comment().contains(filter.search, Qt::CaseInsensitive)) {
            ret += r;
        }
    }
    return new ResultsStream(QStringLiteral("PkgStream"), ret);
}

Transaction *PkgBackend::installApplication(AbstractResource *app)
{
    return new PkgTransaction(qobject_cast<PkgResource *>(app), Transaction::InstallRole);
}

Transaction *PkgBackend::installApplication(AbstractResource *app, const AddonList &)
{
    return installApplication(app);
}

Transaction *PkgBackend::removeApplication(AbstractResource *app)
{
    return new PkgTransaction(qobject_cast<PkgResource *>(app), Transaction::RemoveRole);
}

InlineMessage *PkgBackend::explainDysfunction() const
{
    return new InlineMessage(InlineMessage::Error, QStringLiteral("emblem-error"), QStringLiteral("No package repository found (var/lib/pkg/repo/INDEX)."));
}

