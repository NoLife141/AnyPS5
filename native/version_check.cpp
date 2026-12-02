#include "version_check.hpp"

#include "components.hpp"
#include "core.hpp"
#include "launcher_version.hpp"

#include <QDesktopServices>
#include <QDialog>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>

namespace launcher {
namespace {

constexpr int closeDelayMs = 5000;
constexpr int requestTimeoutMs = 3500;
constexpr int versionLimit = 64;

class UpdateNotice final : public QDialog
{
public:
    UpdateNotice(QWidget& parent, const QString& version) : QDialog(&parent)
    {
        setObjectName("updateNotice");
        setWindowTitle("Launcher");
        setWindowFlag(Qt::WindowContextHelpButtonHint, false);
        setAttribute(Qt::WA_DeleteOnClose);
        setFixedWidth(360);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto* body = new QVBoxLayout;
        body->setContentsMargins(18, 18, 18, 18);
        body->setSpacing(6);
        body->addWidget(text("Update available", "sectionTitle"));
        body->addWidget(text(QString("Version %1 is available. You’re running %2.").arg(version, QString::fromLatin1(build::version)), "muted", true));
        layout->addLayout(body);

        auto* footer = new QFrame;
        footer->setObjectName("updateFooter");
        auto* actions = new QHBoxLayout(footer);
        actions->setContentsMargins(18, 12, 18, 12);
        actions->setSpacing(12);
        actions->addStretch();
        auto* github = button("Open on GitHub");
        github->setAutoDefault(false);
        actions->addWidget(github);
        closeButton_ = button("Close");
        closeButton_->setFixedWidth(92);
        closeButton_->setDefault(true);
        actions->addWidget(closeButton_);
        closeButton_->setFocus(Qt::OtherFocusReason);
        layout->addWidget(footer);

        countdown_.setInterval(100);
        connect(github, &QPushButton::clicked, this, [] {
            QDesktopServices::openUrl(QUrl(upstream + "/tree/launcher"));
        });
        connect(closeButton_, &QPushButton::clicked, this, &UpdateNotice::reject);
        connect(&countdown_, &QTimer::timeout, this, [this] {
            const auto elapsed = started_.elapsed();
            if (elapsed >= closeDelayMs) {
                countdown_.stop();
                QDialog::reject();
                return;
            }
            closeButton_->setText(QString::number((closeDelayMs - elapsed + 999) / 1000));
        });
    }

    void reject() override
    {
        if (started_.isValid())
            return;
        started_.start();
        closeButton_->setText(QString::number(closeDelayMs / 1000));
        countdown_.start();
    }

private:
    QElapsedTimer started_;
    QTimer countdown_;
    QPushButton* closeButton_;
};

} // namespace

void checkVersion(QWidget& parent, const QUrl& endpoint, bool loopbackOnly)
{
    if (!endpoint.isValid() || endpoint.host().isEmpty() || !endpoint.userInfo().isEmpty())
        return;
    if (loopbackOnly ? endpoint.scheme() != "http" || !QHostAddress(endpoint.host()).isLoopback()
                     : endpoint.scheme() != "https")
        return;

    auto* network = new QNetworkAccessManager(&parent);
    if (loopbackOnly)
        network->setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(endpoint);
    request.setRawHeader("Accept", "text/plain");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    auto* reply = network->get(request);
    reply->setReadBufferSize(versionLimit + 1);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > versionLimit)
            reply->abort();
    });
    QTimer::singleShot(requestTimeoutMs, reply, [reply] {
        if (!reply->isFinished())
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, network, [network, reply, &parent] {
        network->deleteLater();
        if (reply->error() != QNetworkReply::NoError
            || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
            return;
        const auto response = reply->readAll();
        if (response.size() > versionLimit)
            return;
        const auto value = QString::fromLatin1(response).trimmed();
        qsizetype parsed = 0;
        const auto remote = QVersionNumber::fromString(value, &parsed);
        const auto installed = QVersionNumber::fromString(QString::fromLatin1(build::version));
        if (parsed == value.size() && remote.segmentCount() == 3 && remote > installed) {
            auto* notice = new UpdateNotice(parent, remote.toString());
            notice->open();
            nativeCaption(*notice);
        }
    });
}

} // namespace launcher
