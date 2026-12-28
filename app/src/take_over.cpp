#include "take_over.hpp"

#include <QFile>

#include <cstdio>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

namespace clip::app {

TakeOver::TakeOver(ProgramFiles& files, std::function<bool()> isInUse, bool areFilesRefused)
    : m_files(files), m_isInUse(std::move(isInUse)), m_refused(areFilesRefused ? files.state() : 0)
{
    connect(&m_files, &ProgramFiles::changed, this, &TakeOver::filesChanged);
    m_checkLimit.setSingleShot(true);
    m_checkLimit.setInterval(m_times.checkMs);
    connect(&m_checkLimit, &QTimer::timeout, this, [this] { checkDone(false); });
    m_again.setInterval(m_times.againMs);
    connect(&m_again, &QTimer::timeout, this, &TakeOver::look);
}

TakeOver::~TakeOver() { dropCheck(); }

void TakeOver::filesChanged()
{
    if (!m_files.isSettled()) {
        dropCheck();
        setReady(false);
    } else if (!m_isReady && !m_check && m_files.state() != m_refused) {
        startCheck();
    }
}

void TakeOver::startCheck()
{
    m_checked = m_files.state();
    m_check = std::make_unique<QProcess>();
    m_check->setStandardInputFile(QProcess::nullDevice());
    m_check->setStandardOutputFile(QProcess::nullDevice());
    m_check->setStandardErrorFile(QProcess::nullDevice());
    connect(m_check.get(), &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        checkDone(status == QProcess::NormalExit && (code == 0 || code == 3)); // 3: it does not fit Qt, but may be better than this one
    });
    connect(m_check.get(), &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            checkDone(false);
    });
    m_checkLimit.start();
    m_check->start(m_files.program(), {QStringLiteral("--check")});
}

void TakeOver::checkDone(bool isGood)
{
    dropCheck();
    m_files.look(); // the files may have changed under the check
    if (m_files.state() != m_checked || !m_files.isSettled())
        return;
    if (isGood)
        setReady(true);
    else
        m_refused = m_checked;
}

void TakeOver::dropCheck()
{
    m_checkLimit.stop();
    if (!m_check)
        return;
    m_check->disconnect(this);
    if (m_check->state() != QProcess::NotRunning)
        m_check->kill();
    m_check.release()->deleteLater(); // it may be just telling
}

void TakeOver::setReady(bool on)
{
    if (std::exchange(m_isReady, on) == on)
        return;
    if (on) {
        m_again.start();
        QMetaObject::invokeMethod(this, &TakeOver::look, Qt::QueuedConnection);
    } else {
        m_again.stop();
    }
    emit readyChanged();
}

void TakeOver::look()
{
    if (!m_isReady || m_isInUse())
        return;
    m_files.look();
    if (!m_isReady)
        return;
    m_again.stop();
    emit due();
}

namespace {

const QByteArray afterUpdate = "--after-update";

} // namespace

Successor::Successor(const ProgramFiles& files, QByteArray argument)
    : m_program(QFile::encodeName(files.program())), m_argument(std::move(argument)),
      m_recorderFile(files.recorderFile() < 0 ? -1 : ::fcntl(files.recorderFile(), F_DUPFD_CLOEXEC, 3))
{}

Successor::~Successor()
{
    if (m_recorderFile >= 0)
        ::close(m_recorderFile);
}

void Successor::run() const
{
    const auto start = [this](const char* file, const QByteArray& more) {
        // The name stays that of the program, whichever file it is.
        std::vector<char*> arguments{const_cast<char*>(m_program.constData())};
        for (const QByteArray* argument : {&m_argument, &afterUpdate, &more}) {
            if (!argument->isEmpty())
                arguments.push_back(const_cast<char*>(argument->constData()));
        }
        arguments.push_back(nullptr);
        ::execv(file, arguments.data());
    };
    start(m_program.constData(), {});
    std::perror("clip: the new version could not be started");
    if (m_recorderFile >= 0)
        ::fcntl(m_recorderFile, F_SETFD, 0);
    start("/proc/self/exe", "--stay=" + QByteArray::number(m_recorderFile));
    std::perror("clip: Clip could not be started again");
}

} // namespace clip::app
