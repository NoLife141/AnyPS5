#pragma once

class QUrl;
class QWidget;

namespace launcher {

void checkVersion(QWidget& parent, const QUrl& endpoint, bool loopbackOnly);

}
