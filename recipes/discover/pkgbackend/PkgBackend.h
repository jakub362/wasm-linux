// Wasm Linux: Discover backend for the `pkg` package manager (/usr/bin/pkg).
// Packages come from $PKG_ROOT/var/lib/pkg/repo/INDEX (name|version|mode|size|file|depends|description),
// installed ones from $PKG_ROOT/var/lib/pkg/installed/<name> (first line: version). Installing and removing run
// `pkg install NAME` / `pkg remove NAME` with QProcess (no fork() needed).
#pragma once

#include <QHash>
#include <QProcess>
#include <QTimer>
#include <Transaction/Transaction.h>
#include <resources/AbstractResource.h>
#include <resources/AbstractResourcesBackend.h>
#include <resources/StandardBackendUpdater.h>

class PkgBackend;

class PkgResource : public AbstractResource
{
    Q_OBJECT
public:
    PkgResource(const QString &name, const QString &version, quint64 size, const QString &desc, const QString &deps, PkgBackend *parent);

    QList<PackageState> addonsInformation() override { return {}; }
    QString section() override { return QStringLiteral("Packages"); }
    QString origin() const override { return QStringLiteral("Wasm Linux"); }
    QString longDescription() override;
    QString availableVersion() const override { return m_version; }
    QString installedVersion() const override { return m_installed; }
    QJsonArray licenses() override { return {}; }
    quint64 size() override { return m_size; }
    bool hasCategory(const QString &category) const override { return category == QLatin1String("pkg"); }
    AbstractResource::State state() override;
    QVariant icon() const override { return QStringLiteral("package-x-generic"); }
    QString comment() override { return m_desc; }
    QString name() const override { return m_name; }
    QString packageName() const override { return m_name; }
    AbstractResource::Type type() const override { return AbstractResource::Application; }
    bool canExecute() const override { return false; }
    void invokeApplication() const override { }
    void fetchChangelog() override { Q_EMIT changelogFetched(QString()); }
    QUrl url() const override { return QUrl(QLatin1String("pkg://") + m_name); }
    QString author() const override { return QStringLiteral("Wasm Linux"); }
    QString sourceIcon() const override { return QStringLiteral("package-x-generic"); }
    QDate releaseDate() const override { return {}; }

    void refresh(const QString &version, quint64 size, const QString &desc, const QString &deps);
    void setInstalled(const QString &version);
    const QString &dependencies() const { return m_deps; }

private:
    QString m_name, m_version, m_desc, m_deps, m_installed;
    quint64 m_size;
};

class PkgTransaction : public Transaction
{
    Q_OBJECT
public:
    PkgTransaction(PkgResource *res, Role role);
    void cancel() override;
    void proceed() override { }

private:
    void finished(int code, QProcess::ExitStatus status);
    PkgResource *m_res;
    QProcess *m_proc;
    QByteArray m_out;
};

class PkgBackend : public AbstractResourcesBackend
{
    Q_OBJECT
public:
    explicit PkgBackend(QObject *parent = nullptr);

    int updatesCount() const override { return m_updater->updatesCount(); }
    AbstractBackendUpdater *backendUpdater() const override { return m_updater; }
    AbstractReviewsBackend *reviewsBackend() const override { return nullptr; }
    ResultsStream *search(const AbstractResourcesBackend::Filters &filter) override;
    bool isValid() const override { return !m_resources.isEmpty(); }
    Transaction *installApplication(AbstractResource *app) override;
    Transaction *installApplication(AbstractResource *app, const AddonList &addons) override;
    Transaction *removeApplication(AbstractResource *app) override;
    void checkForUpdates() override { reload(); }
    QString displayName() const override { return QStringLiteral("Wasm Linux packages"); }
    bool hasApplications() const override { return true; }
    int fetchingUpdatesProgress() const override { return 100; }
    InlineMessage *explainDysfunction() const override;

    static QString root();
    QString installedVersion(const QString &name) const;
    void reload();

private:
    QHash<QString, PkgResource *> m_resources;
    StandardBackendUpdater *m_updater;
};
