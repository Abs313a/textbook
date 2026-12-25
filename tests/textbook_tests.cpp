#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QLocale>
#include <QMap>
#include <QElapsedTimer>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusObjectPath>
#include <QSemaphore>
#include <QThread>
#include <QQmlComponent>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickView>
#include <QQuickTextDocument>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QTextBlock>
#include <QTextLayout>
#include <QTextDocument>
#include <QtTest>

#include <cmath>

#include <sys/stat.h>
#include <sys/types.h>
#include <signal.h>
#include <unistd.h>

#include "arguments.h"
#include "document.h"
#include "editing.h"
#include "filetree.h"
#include "launcher.h"
#include "portalfilepicker.h"
#include "highlighter.h"
#include "theme.h"

namespace {

// Delete as a keyboard sends it: with the DEL character as its text,
// which QTest::keyClick leaves out.
void pressDelete(QWindow *window) {
    for (QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent event(type, Qt::Key_Delete, Qt::NoModifier, QString(QChar(0x7f)));
        QGuiApplication::sendEvent(window, &event);
    }
}

// The folder of the app's sources.
QString sourceFolder() {
    return QFileInfo(QFINDTESTDATA("../src/main.cpp")).absolutePath();
}

}

class FakePortalRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Request")

public:
    bool closed = false;

public slots:
    void Close() { closed = true; }
};

class FakePortalChooser : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.FileChooser")

public:
    QVariantMap lastOptions;
    QString lastRequestPath;

    FakePortalChooser(QDBusConnection bus, QString clientService, FakePortalRequest *request, QObject *parent = nullptr)
        : QObject(parent), m_bus(bus), m_clientService(std::move(clientService)), m_request(request) {}

public slots:
    QDBusObjectPath OpenFile(const QString &, const QString &, const QVariantMap &options) { return handle(options); }
    QDBusObjectPath SaveFile(const QString &, const QString &, const QVariantMap &options) { return handle(options); }

private:
    QDBusObjectPath handle(const QVariantMap &options) {
        lastOptions = options;
        QString sender = m_clientService.mid(1);
        sender.replace(QLatin1Char('.'), QLatin1Char('_'));
        lastRequestPath = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
                              .arg(sender, options.value("handle_token").toString());
        m_bus.unregisterObject(lastRequestPath);
        m_bus.registerObject(lastRequestPath, m_request, QDBusConnection::ExportAllSlots);
        return QDBusObjectPath(lastRequestPath);
    }

    QDBusConnection m_bus;
    QString m_clientService;
    FakePortalRequest *m_request;
};

class TextbookTests : public QObject {
    Q_OBJECT

private slots:
    // Before any QML loads, as Textbook itself does.
    // As main() sets them. The locale also sorts the files, by their numbers
    // too, which the C locale a package is built in doesn't.
    void initTestCase()
    {
        QQuickStyle::setStyle("Material");
        QLocale::setDefault(QLocale(QLocale::English));
    }

    // Decoding.

    void decodesLfAndCrlf()
    {
        auto lf = Document::decode("a\nb\n");
        QVERIFY(lf.ok);
        QVERIFY(!lf.crlf);
        QCOMPARE(lf.text, QString("a\nb\n"));

        auto crlf = Document::decode("a\r\nb\r\n");
        QVERIFY(crlf.ok);
        QVERIFY(crlf.crlf);
        QVERIFY(!crlf.mixed);
        QCOMPARE(crlf.text, QString("a\nb\n"));

        auto mixed = Document::decode("a\r\nb\r\nc\n");
        QVERIFY(mixed.ok);
        QVERIFY(mixed.crlf);
        QVERIFY(mixed.mixed);
    }

    void refusesWhatCantRoundTrip()
    {
        QVERIFY(!Document::decode(QByteArray("a\0b", 3)).ok);
        QVERIFY(!Document::decode("caf\xE9\n").ok);           // Latin-1, not UTF-8
        QVERIFY(!Document::decode("a\rb\n").ok);              // lone CR
        QVERIFY(!Document::decode("a\xEF\xB7\xAF" "b").ok);   // U+FDEF, U+2029's stand-in
        // U+FDD0 and U+FDD1, which Qt's text document saves as line breaks.
        QVERIFY(!Document::decode("a\xEF\xB7\x90" "b\n").ok);
        QVERIFY(!Document::decode("a\xEF\xB7\x91" "b\n").ok);
        QVERIFY(Document::decode("").ok);
        // A sequence cut off at the end, which a stateful decoder holds back
        // without an error, so saving would drop it.
        QVERIFY(!Document::decode("a\xE2\x82").ok);
    }

    void keepsTheBom()
    {
        auto d = Document::decode("\xEF\xBB\xBFkey = 1\n");
        QVERIFY(d.ok);
        QVERIFY(d.bom);
        QCOMPARE(d.text, QString("key = 1\n"));
    }

    void roundTripsByteForByte_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("lf") << QByteArray("a = 1\nb = 2\n");
        QTest::newRow("no final newline") << QByteArray("a = 1\nb = 2");
        QTest::newRow("blank final lines") << QByteArray("a\n\n\n");
        QTest::newRow("crlf") << QByteArray("[s]\r\nk=v\r\n");
        QTest::newRow("bom") << QByteArray("\xEF\xBB\xBF" "x\n");
        QTest::newRow("double bom") << QByteArray("\xEF\xBB\xBF\xEF\xBB\xBF" "x\n");
        QTest::newRow("nbsp and tabs") << QByteArray("a\xC2\xA0" "b\n\tc\n");
        QTest::newRow("line separator") << QByteArray("a\xE2\x80\xA8" "b\n");
        QTest::newRow("paragraph separator") << QByteArray("a\xE2\x80\xA9" "b\n");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("only newline") << QByteArray("\n");
        QTest::newRow("unicode") << QByteArray("名前 = \"ø\" # 🎉\n");
    }

    void roundTripsByteForByte()
    {
        QFETCH(QByteArray, bytes);
        const auto decoded = Document::decode(bytes);
        QVERIFY(decoded.ok);
        QTextDocument document;
        document.setPlainText(decoded.text);
        QCOMPARE(Document::encode(&document, decoded.bom, decoded.crlf), bytes);
    }

    void asksBeforeOpeningLargeFiles()
    {
        QVERIFY(!Document::tooLarge(1000, "a\nb\n"));
        QVERIFY(Document::tooLarge(Document::LargeFileBytes + 1, "a"));
        QVERIFY(Document::tooLarge(30000, QString(Document::LongLineChars + 1, 'x')));
        QVERIFY(Document::tooLarge(30000, "a\n" + QString(Document::LongLineChars + 1, 'x')));

        QTemporaryDir dir;
        const QString path = dir.filePath("long.json");
        write(path, QByteArray(Document::LongLineChars + 10, 'x'));
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(!doc.open(path));
        QCOMPARE(doc.problem(), QString("TooLarge"));
        QVERIFY(text.isEmpty());
        doc.openAnyway();
        QCOMPARE(doc.problem(), QString("None"));
        QCOMPARE(text.characterCount() - 1, Document::LongLineChars + 10);
        QVERIFY(doc.editable());
    }

    void detectsIndentation()
    {
        QCOMPARE(Document::detectIndent("a {\n    b {\n        c\n    }\n}\n"), QString("    "));
        QCOMPARE(Document::detectIndent("a:\n  b:\n    c: 1\n  d: 2\n"), QString("  "));
        QCOMPARE(Document::detectIndent("a {\n\tb\n\tc\n}\n"), QString("\t"));
        QCOMPARE(Document::detectIndent("flat\nfile\n"), QString());
    }

    // Opening.

    void opensAndRefuses()
    {
        QTemporaryDir dir;
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);

        QVERIFY(!doc.open(dir.filePath("missing/new.conf")));
        QCOMPARE(doc.problem(), QString("NotFound"));

        QVERIFY(!doc.open(dir.path()));
        QCOMPARE(doc.problem(), QString("NotRegular"));

        QVERIFY(::mkfifo(QFile::encodeName(dir.filePath("fifo")).constData(), 0600) == 0);
        QVERIFY(!doc.open(dir.filePath("fifo")));
        QCOMPARE(doc.problem(), QString("NotRegular"));

        write(dir.filePath("binary"), QByteArray("\x7F" "ELF\0\0", 6));
        QVERIFY(!doc.open(dir.filePath("binary")));
        QCOMPARE(doc.problem(), QString("NotText"));
        QVERIFY(!doc.editable());

        write(dir.filePath("secret"), "x\n");
        QFile::setPermissions(dir.filePath("secret"), QFile::WriteOwner);
        if (::geteuid() != 0) {
            QVERIFY(!doc.open(dir.filePath("secret")));
            QCOMPARE(doc.problem(), QString("NotReadable"));
        }

        write(dir.filePath("ok.toml"), "a = 1\r\nb = 2\n");
        QVERIFY(doc.open(dir.filePath("ok.toml")));
        QCOMPARE(doc.problem(), QString("MixedEndings"));
        QCOMPARE(doc.language(), QString("toml"));
        QVERIFY(!doc.modified());
    }

    // Saving.

    void savesAtomicallyKeepingTheMode()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.conf");
        write(path, "a = 1\n");
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup);
        const ino_t before = inode(path);

        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        append(&text, "b = 2\n");
        QVERIFY(doc.modified());
        QVERIFY(doc.save());
        QVERIFY(!doc.modified());
        QCOMPARE(read(path), QByteArray("a = 1\nb = 2\n"));
        QCOMPARE(mode(path), 0640);
        QVERIFY(inode(path) != before); // replaced, not rewritten
    }

    void savesThroughSymlinks()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("store");
        const QString target = dir.filePath("store/real.lua"), link = dir.filePath("link.lua");
        write(target, "x = 1\n");
        QVERIFY(QFile::link(target, link));

        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(link));
        QCOMPARE(doc.path(), link);
        append(&text, "y = 2\n");
        QVERIFY(doc.save());
        QVERIFY(QFileInfo(link).isSymLink());
        QCOMPARE(read(target), QByteArray("x = 1\ny = 2\n"));
    }

    void asksWhenALinkIsRetargeted()
    {
        QTemporaryDir dir;
        const QString one = dir.filePath("one"), two = dir.filePath("two"), link = dir.filePath("link");
        write(one, "1\n");
        write(two, "2\n");
        QVERIFY(QFile::link(one, link));

        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(link));
        QFile::remove(link);
        QVERIFY(QFile::link(two, link));
        append(&text, "more\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("Retargeted"));
        QCOMPARE(read(two), QByteArray("2\n"));
        QCOMPARE(read(one), QByteArray("1\n"));
    }

    // A new file in a folder reached through a link (a dotfiles checkout
    // linked into ~/.config) saves again after the save that made it.
    void savesANewFileTwiceThroughALinkedFolder()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("dotfiles/kitty");
        QVERIFY(QFile::link(dir.filePath("dotfiles/kitty"), dir.filePath("kitty")));
        const QString path = dir.filePath("kitty/new.conf");

        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        append(&text, "a = 1\n");
        QVERIFY(doc.save());
        append(&text, "b = 2\n");
        QVERIFY(doc.save());
        QCOMPARE(doc.problem(), QString("None"));
        QCOMPARE(read(dir.filePath("dotfiles/kitty/new.conf")), QByteArray("a = 1\nb = 2\n"));

        // And a new file made there by Save As.
        QVERIFY(doc.saveAsUrl(QUrl::fromLocalFile(dir.filePath("kitty/copy.conf"))));
        append(&text, "c = 3\n");
        QVERIFY(doc.save());
        QCOMPARE(doc.problem(), QString("None"));
        QCOMPARE(read(dir.filePath("dotfiles/kitty/copy.conf")), QByteArray("a = 1\nb = 2\nc = 3\n"));
    }

    void neverSavesOverAnUnseenVersion()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.conf");
        write(path, "a = 1\n");

        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        // Same size, different content: mtime and size wouldn't catch it.
        write(path, "a = 2\n");
        append(&text, "mine\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("Conflict"));
        QCOMPARE(read(path), QByteArray("a = 2\n"));

        QVERIFY(doc.overwrite());
        QCOMPARE(read(path), QByteArray("a = 1\nmine\n"));
    }

    void asksBeforeRecreatingADeletedFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("gone.conf");
        write(path, "a\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        QFile::remove(path);
        append(&text, "b\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("DeletedOnDisk"));
        QVERIFY(!QFile::exists(path));
        QVERIFY(doc.overwrite());
        QCOMPARE(read(path), QByteArray("a\nb\n"));
    }

    void asksBeforeWritingInPlace()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("linked.conf"), other = dir.filePath("other-name.conf");
        write(path, "a\n");
        QVERIFY(::link(QFile::encodeName(path).constData(), QFile::encodeName(other).constData()) == 0);

        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        append(&text, "b\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("NeedsInPlace"));
        QCOMPARE(read(path), QByteArray("a\n"));

        QVERIFY(doc.overwriteInPlace());
        QCOMPARE(read(other), QByteArray("a\nb\n")); // the hard link survived
        QVERIFY(!doc.modified());
    }

    // Overwriting in place, after the question, still never saves over a
    // version of the file the user hasn't seen.
    void overwritingInPlaceChecksTheDiskFirst()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("linked.conf"), other = dir.filePath("other.conf");
        write(path, "a\n");
        QVERIFY(::link(QFile::encodeName(path).constData(), QFile::encodeName(other).constData()) == 0);
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        append(&text, "mine\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("NeedsInPlace"));

        write(other, "theirs\n");
        QVERIFY(!doc.overwriteInPlace());
        QCOMPARE(doc.problem(), QString("Conflict"));
        QCOMPARE(read(path), QByteArray("theirs\n"));
    }

    void stopsWhenTheDiskCantBeChecked()
    {
        if (::geteuid() == 0)
            QSKIP("root can read anything");
        QTemporaryDir dir;
        const QString path = dir.filePath("a.conf");
        write(path, "a\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        QFile::setPermissions(path, QFile::WriteOwner);
        append(&text, "b\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("SaveFailed"));
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
        QCOMPARE(read(path), QByteArray("a\n"));
    }

    // A reload that can't use what's on disk keeps the editor as it was.
    void failedReloadKeepsTheEdits()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.conf");
        write(path, "a\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        append(&text, "mine\n");
        write(path, QByteArray("\xFF\xFE", 2));
        doc.reload();
        QCOMPARE(doc.problem(), QString("NotText"));
        QCOMPARE(text.toPlainText(), QString("a\nmine\n"));
        QVERIFY(doc.modified());
        QVERIFY(doc.editable());

        QFile::remove(path);
        doc.reload();
        QCOMPARE(doc.problem(), QString("DeletedOnDisk"));
        QCOMPARE(text.toPlainText(), QString("a\nmine\n"));
    }

    void failedSaveAsKeepsTheFile()
    {
        if (::geteuid() == 0)
            QSKIP("root can write anything");
        QTemporaryDir dir;
        const QString path = dir.filePath("a.conf");
        write(path, "a\n");
        QDir(dir.path()).mkdir("sealed");
        QFile::setPermissions(dir.filePath("sealed"), QFile::ReadOwner | QFile::ExeOwner);
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        QVERIFY(!doc.saveAsUrl(QUrl::fromLocalFile(dir.filePath("sealed/b.conf"))));
        QCOMPARE(doc.path(), path);
        QFile::setPermissions(dir.filePath("sealed"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    // A refused file leaves the editor empty; Save As over it, which the
    // dialog suggests, would truncate it.
    void saveAsNeedsAFileToSave()
    {
        QTemporaryDir dir;
        const QString binary = dir.filePath("binary");
        write(binary, QByteArray("\x7F" "ELF\0\0", 6));
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(!doc.open(binary));
        QVERIFY(!doc.saveAsUrl(QUrl::fromLocalFile(binary)));
        QCOMPARE(read(binary), QByteArray("\x7F" "ELF\0\0", 6));

        if (::geteuid() == 0)
            return;
        // A file the user can't write is loaded, and Save As is its way out.
        const QString locked = dir.filePath("locked.conf"), copy = dir.filePath("copy.conf");
        write(locked, "a = 1\n");
        QFile::setPermissions(locked, QFile::ReadOwner);
        QVERIFY(doc.open(locked));
        QVERIFY(doc.locked());
        QVERIFY(doc.saveAsUrl(QUrl::fromLocalFile(copy)));
        QCOMPARE(read(copy), QByteArray("a = 1\n"));
    }

    // A rename would hand the file to the user's own group.
    void asksBeforeChangingTheGroup()
    {
        gid_t groups[64];
        const int count = ::getgroups(64, groups);
        gid_t other = ::getegid();
        for (int i = 0; i < count; ++i)
            if (groups[i] != ::getegid())
                other = groups[i];
        if (other == ::getegid())
            QSKIP("needs a second group to give the file");

        QTemporaryDir dir;
        const QString path = dir.filePath("shared.conf");
        write(path, "a\n");
        QVERIFY(::chown(QFile::encodeName(path).constData(), -1, other) == 0);
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        append(&text, "b\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("NeedsInPlace"));
        QVERIFY(doc.overwriteInPlace());
        struct stat st;
        QVERIFY(::stat(QFile::encodeName(path).constData(), &st) == 0);
        QCOMPARE(st.st_gid, other);
    }

    void asksBeforeDroppingSpecialBits()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("tool.sh");
        write(path, "echo hi\n");
        QVERIFY(::chmod(QFile::encodeName(path).constData(), 02755) == 0);
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        append(&text, "echo bye\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("NeedsInPlace"));
        QVERIFY(doc.overwriteInPlace());
        QCOMPARE(mode(path), 02755);
    }

    void unlocksWhenTheFileBecomesWritable()
    {
        if (::geteuid() == 0)
            QSKIP("root can write anything");
        QTemporaryDir dir;
        const QString path = dir.filePath("a.conf");
        write(path, "a = 1\n");
        QFile::setPermissions(path, QFile::ReadOwner);
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        QVERIFY(doc.locked());

        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
        QTRY_VERIFY(!doc.locked());
        QVERIFY(doc.editable());
        QCOMPARE(doc.problem(), QString("None"));
    }

    void reportsFilesItCantWrite()
    {
        if (::geteuid() == 0)
            QSKIP("root can write anything");
        QTemporaryDir dir;
        const QString path = dir.filePath("ro.conf");
        write(path, "a\n");
        QFile::setPermissions(path, QFile::ReadOwner);
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        QCOMPARE(doc.problem(), QString("NotWritable"));
        QVERIFY(!doc.editable());
        QVERIFY(doc.locked());
        QVERIFY(!doc.save());
        QCOMPARE(read(path), QByteArray("a\n"));

        // Writable at open, read-only by save time: the save says so.
        const QString later = dir.filePath("later.conf");
        write(later, "a\n");
        QVERIFY(doc.open(later));
        QVERIFY(doc.editable());
        QVERIFY(!doc.locked());
        QFile::setPermissions(later, QFile::ReadOwner);
        append(&text, "b\n");
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("NotWritable"));

        // A new file in a folder the user can't write opens locked, too.
        QDir(dir.path()).mkdir("sealed");
        QFile::setPermissions(dir.filePath("sealed"), QFile::ReadOwner | QFile::ExeOwner);
        QVERIFY(doc.open(dir.filePath("sealed/new.conf")));
        QVERIFY(doc.locked());
        QVERIFY(!doc.editable());
        QCOMPARE(doc.problem(), QString("NotWritable"));
        QFile::setPermissions(dir.filePath("sealed"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    // Qt Quick draws only the visible lines of a long text, but turns that on
    // only when the text arrives through the TextEdit itself. Loaded behind
    // its back, every keystroke in a 10,000-line file redrew it all.
    void longFilesDrawOnlyWhatsVisible()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nTextEdit { textFormat: TextEdit.PlainText }", {});
        std::unique_ptr<QQuickItem> edit(qobject_cast<QQuickItem *>(component.create()));
        QVERIFY(edit);

        QTemporaryDir dir;
        QByteArray lines;
        for (int i = 0; i < 2000; ++i)
            lines += "key_" + QByteArray::number(i) + " = value\n";
        write(dir.filePath("long.conf"), lines);
        Document doc;
        doc.attach(edit.get());
        QVERIFY(doc.open(dir.filePath("long.conf")));
        QVERIFY(edit->flags() & QQuickItem::ItemObservesViewport);

        // A reload replaces the text undoably, past the text property.
        write(dir.filePath("grows.conf"), "a = 1\n");
        QVERIFY(doc.open(dir.filePath("grows.conf")));
        QVERIFY(!(edit->flags() & QQuickItem::ItemObservesViewport));
        write(dir.filePath("grows.conf"), lines);
        doc.reload();
        QCOMPARE(edit->property("text").toString().size(), lines.size());
        QVERIFY(edit->flags() & QQuickItem::ItemObservesViewport);

        // Shrinking it keeps the flag, since undo brings the long text back.
        write(dir.filePath("grows.conf"), "a = 1\n");
        doc.reload();
        undo(edit.get());
        QCOMPARE(edit->property("text").toString().size(), lines.size());
        QVERIFY(edit->flags() & QQuickItem::ItemObservesViewport);
    }

    void createsNewFiles()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("new.yaml");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));
        QCOMPARE(doc.problem(), QString("None"));
        QCOMPARE(doc.indentUnit(), QString("  "));
        append(&text, "a: 1");
        QVERIFY(doc.save());
        QCOMPARE(read(path), QByteArray("a: 1"));
    }

    void followsTheDisk()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("live.conf");
        write(path, "a = 1\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));

        // No unsaved changes: reloads quietly, and the reload can be undone.
        replace(path, "a = 2\n");
        QTRY_COMPARE(text.toPlainText(), QString("a = 2\n"));
        QVERIFY(!doc.modified());
        QCOMPARE(doc.problem(), QString("None"));

        // Unsaved changes: asks.
        append(&text, "mine\n");
        replace(path, "a = 3\n");
        QTRY_COMPARE(doc.problem(), QString("ChangedOnDisk"));
        QVERIFY(text.toPlainText().contains("mine"));
        doc.keepMine();
        QVERIFY(doc.save());
        QCOMPARE(read(path), QByteArray("a = 2\nmine\n"));

        // Textbook's own save doesn't count as news.
        QTest::qWait(250);
        QCOMPARE(doc.problem(), QString("None"));
    }

    // A file that grows past the limit while open is put aside, and opening
    // it anyway replaces the text as one undoable step, like any reload.
    void openAnywayAfterAReloadCanBeUndone()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("grows.conf");
        write(path, "a = 1\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));

        replace(path, QByteArray(Document::LargeFileBytes + 1, 'x'));
        QTRY_COMPARE(doc.problem(), QString("TooLarge"));
        QCOMPARE(text.toPlainText(), QString("a = 1\n"));
        append(&text, "mine\n");
        doc.openAnyway();
        QCOMPARE(text.characterCount() - 1, Document::LargeFileBytes + 1);
        text.undo();
        QCOMPARE(text.toPlainText(), QString("a = 1\nmine\n"));
    }

    // Reading a FIFO waits for a writer, which would freeze the window.
    void neverReadsAFifoThatReplacedTheFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.conf");
        write(path, "a = 1\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(path));

        const QString fifo = dir.filePath("fifo");
        QVERIFY(::mkfifo(QFile::encodeName(fifo).constData(), 0600) == 0);
        QVERIFY(::rename(QFile::encodeName(fifo).constData(), QFile::encodeName(path).constData()) == 0);
        QTRY_COMPARE(doc.problem(), QString("NotRegular"));
        QCOMPARE(text.toPlainText(), QString("a = 1\n"));
        QVERIFY(!doc.save());
    }

    // Arguments.

    void parsesArguments()
    {
        auto a = Arguments::parse({"textbook", "+12", "--", "-weird name"});
        QCOMPARE(a.line, 12);
        QCOMPARE(a.path, QString("-weird name"));
        QVERIFY(a.error.isEmpty());

        QCOMPARE(Arguments::parse({"textbook", "--", "+5"}).path, QString("+5"));
        QCOMPARE(Arguments::parse({"textbook", "file:///etc/hosts"}).path, QString("/etc/hosts"));
        QCOMPARE(Arguments::parse({"textbook", "a:12"}).path, QString("a:12"));
        QVERIFY(!Arguments::parse({"textbook", "https://example.com/x"}).error.isEmpty());
        QVERIFY(!Arguments::parse({"textbook", "a", "b"}).error.isEmpty());
        QVERIFY(!Arguments::parse({"textbook", "--wait", "a"}).error.isEmpty());
        QVERIFY(Arguments::parse({"textbook"}).path.isEmpty());
        // After --, even a name that looks like a URL is a filename.
        QCOMPARE(Arguments::parse({"textbook", "--", "a://b"}).path, QString("a://b"));
        QVERIFY(Arguments::parse({"textbook", "--", "a://b"}).error.isEmpty());
    }

    // The sidebar's files.

    void listsFoldersFirstWithoutDotfiles()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("b-folder/inner");
        QDir(dir.path()).mkpath("A-folder");
        QDir(dir.path()).mkpath(".git");
        write(dir.filePath("z.conf"), "");
        write(dir.filePath("a.lua"), "");
        write(dir.filePath("file10.toml"), "");
        write(dir.filePath("file9.toml"), "");
        write(dir.filePath(".hidden"), "");
        write(dir.filePath("b-folder/inside.conf"), "");

        FileTree tree;
        tree.setRoot(dir.path());
        QCOMPARE(names(tree), QStringList({"A-folder", "b-folder", "a.lua", "file9.toml", "file10.toml", "z.conf"}));
        QVERIFY(tree.isFolder(1));
        QVERIFY(!tree.isFolder(2));
        QCOMPARE(tree.data(tree.index(0), FileTree::DepthRole).toInt(), 0);
    }

    void showsHiddenFilesOnAskingOrInsideAHiddenFolder()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("home/.config/kitty");
        write(dir.filePath("home/.bashrc"), "");
        write(dir.filePath("home/notes.md"), "");
        write(dir.filePath("home/.config/kitty/.backup"), "");
        write(dir.filePath("home/.config/kitty/kitty.conf"), "");

        FileTree tree;
        tree.setRoot(dir.filePath("home"));
        QVERIFY(!tree.showHidden());
        QCOMPARE(names(tree), QStringList({"notes.md"}));
        tree.setShowHidden(true);
        QCOMPARE(names(tree), QStringList({".config", ".bashrc", "notes.md"}));
        QVERIFY(tree.data(tree.index(0), FileTree::HiddenRole).toBool());
        QVERIFY(!tree.data(tree.index(2), FileTree::HiddenRole).toBool());

        // Started inside a hidden folder, everything shows.
        tree.setRoot(dir.filePath("home/.config/kitty"));
        QVERIFY(tree.showHidden());
        QCOMPARE(names(tree), QStringList({".backup", "kitty.conf"}));
        tree.setRoot(dir.filePath("home"));
        QVERIFY(!tree.showHidden());
    }

    void foldsFoldersOpenAndClosed()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("nvim/scripts");
        write(dir.filePath("nvim/init.lua"), "");
        write(dir.filePath("nvim/scripts/run.sh"), "");
        write(dir.filePath("top.conf"), "");

        FileTree tree;
        tree.setRoot(dir.path());
        QCOMPARE(names(tree), QStringList({"nvim", "top.conf"}));

        tree.expand(0);
        QCOMPARE(names(tree), QStringList({"nvim", "scripts", "init.lua", "top.conf"}));
        QCOMPARE(tree.data(tree.index(2), FileTree::DepthRole).toInt(), 1);
        QCOMPARE(tree.parentOf(2), 0);
        QCOMPARE(tree.parentOf(0), -1);

        tree.expand(1);
        QCOMPARE(names(tree), QStringList({"nvim", "scripts", "run.sh", "init.lua", "top.conf"}));

        // Closing a folder closes those inside it, too.
        tree.toggle(0);
        QCOMPARE(names(tree), QStringList({"nvim", "top.conf"}));
        tree.toggle(0);
        QCOMPARE(names(tree), QStringList({"nvim", "scripts", "init.lua", "top.conf"}));
    }

    void revealsAFileUnderTheRoot()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("a/b");
        write(dir.filePath("a/b/deep.conf"), "");

        FileTree tree;
        tree.setRoot(dir.path());
        const int row = tree.reveal(dir.filePath("a/b/deep.conf"));
        QCOMPARE(row, 2);
        QCOMPARE(tree.pathAt(row), QDir::cleanPath(dir.filePath("a/b/deep.conf")));
        QCOMPARE(tree.reveal("/etc/hosts"), -1);
        QCOMPARE(tree.reveal(dir.filePath("a/missing.conf")), -1);
    }

    void findsNamesByTheirStart()
    {
        QTemporaryDir dir;
        for (const char *name : {"autostart.lua", "bindings.lua", "Bluetooth.conf", "input.lua"})
            write(dir.filePath(name), "");
        FileTree tree;
        tree.setRoot(dir.path());
        QCOMPARE(tree.find("b", 0), 1);
        QCOMPARE(tree.find("b", 2), 2);
        // Around past the end, and in any case.
        QCOMPARE(tree.find("B", 3), 1);
        QCOMPARE(tree.find("blu", 0), 2);
        QCOMPARE(tree.find("z", 0), -1);
    }

    void followsTheFolderOnDisk()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("sub");
        write(dir.filePath("one.conf"), "");

        FileTree tree;
        tree.setRoot(dir.path());
        tree.expand(0);
        QCOMPARE(names(tree), QStringList({"sub", "one.conf"}));

        write(dir.filePath("sub/new.conf"), "");
        QTRY_COMPARE(names(tree), QStringList({"sub", "new.conf", "one.conf"}));
        QFile::remove(dir.filePath("one.conf"));
        QTRY_COMPARE(names(tree), QStringList({"sub", "new.conf"}));
    }

    void deletesToTheTrash()
    {
        // The trash lives under XDG_DATA_HOME; a temporary one keeps the
        // test out of the user's.
        QTemporaryDir dir;
        const QByteArray dataHome = qgetenv("XDG_DATA_HOME");
        qputenv("XDG_DATA_HOME", QFile::encodeName(dir.filePath("data")));
        QDir(dir.path()).mkpath("data");
        QDir(dir.path()).mkpath("root/folder");
        write(dir.filePath("root/a.conf"), "a\n");
        write(dir.filePath("root/folder/b.conf"), "b\n");

        FileTree tree;
        tree.setRoot(dir.filePath("root"));
        QCOMPARE(names(tree), QStringList({"folder", "a.conf"}));
        QCOMPARE(tree.trash(dir.filePath("root/a.conf")), QString());
        QVERIFY(!QFileInfo::exists(dir.filePath("root/a.conf")));
        QCOMPARE(read(dir.filePath("data/Trash/files/a.conf")), QByteArray("a\n"));
        QCOMPARE(names(tree), QStringList({"folder"}));

        // A folder goes whole.
        QCOMPARE(tree.trash(dir.filePath("root/folder")), QString());
        QVERIFY(QFileInfo::exists(dir.filePath("data/Trash/files/folder/b.conf")));
        QCOMPARE(tree.rowCount(), 0);
        QVERIFY(!tree.trash(dir.filePath("root/folder")).isEmpty());
        // Nothing outside the tree, and never the top folder itself.
        write(dir.filePath("outside.conf"), "");
        QVERIFY(!tree.trash(dir.filePath("outside.conf")).isEmpty());
        QVERIFY(!tree.trash(dir.filePath("root")).isEmpty());
        QVERIFY(QFileInfo::exists(dir.filePath("outside.conf")));

        if (dataHome.isNull())
            qunsetenv("XDG_DATA_HOME");
        else
            qputenv("XDG_DATA_HOME", dataHome);
    }

    void movesIntoFolders()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("a/inner");
        QDir(dir.path()).mkpath("b");
        write(dir.filePath("x.conf"), "x\n");
        write(dir.filePath("b/x.conf"), "other\n");
        write(dir.filePath("y.conf"), "y\n");

        FileTree tree;
        tree.setRoot(dir.path());
        QCOMPARE(names(tree), QStringList({"a", "b", "x.conf", "y.conf"}));

        // Into a folder, which opens to show it.
        QCOMPARE(tree.move(dir.filePath("y.conf"), dir.filePath("a")).value("path").toString(), QDir::cleanPath(dir.filePath("a/y.conf")));
        QCOMPARE(read(dir.filePath("a/y.conf")), QByteArray("y\n"));
        QCOMPARE(names(tree), QStringList({"a", "inner", "y.conf", "b", "x.conf"}));

        // Never over something with the same name, or a folder into itself.
        QVERIFY(tree.move(dir.filePath("x.conf"), dir.filePath("b")).contains("error"));
        QCOMPARE(read(dir.filePath("x.conf")), QByteArray("x\n"));
        QVERIFY(tree.move(dir.filePath("a"), dir.filePath("a/inner")).contains("error"));
        QVERIFY(tree.move(dir.filePath("a"), dir.filePath("a")).contains("error"));

        // A whole folder moves, staying open.
        QCOMPARE(tree.move(dir.filePath("a"), dir.filePath("b")).value("path").toString(), QDir::cleanPath(dir.filePath("b/a")));
        QVERIFY(QFileInfo::exists(dir.filePath("b/a/y.conf")));
        QCOMPARE(names(tree), QStringList({"b", "a", "inner", "y.conf", "x.conf", "x.conf"}));
    }

    void createsFilesAndFolders()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("conf");
        write(dir.filePath("conf/a.conf"), "a\n");
        write(dir.filePath("top.lua"), "");

        FileTree tree;
        tree.setRoot(dir.path());
        tree.expand(0);
        QCOMPARE(names(tree), QStringList({"conf", "a.conf", "top.lua"}));
        // Into a folder, beside a file, or at the top with no row.
        const QString conf = QDir::cleanPath(dir.filePath("conf"));
        QCOMPARE(tree.folderAt(0), conf);
        QCOMPARE(tree.folderAt(1), conf);
        QCOMPARE(tree.folderAt(2), QDir::cleanPath(dir.path()));
        QCOMPARE(tree.folderAt(-1), QDir::cleanPath(dir.path()));

        // Never over what's there, and only a plain name.
        QVERIFY(tree.create(conf, "a.conf", false).contains("error"));
        QCOMPARE(read(dir.filePath("conf/a.conf")), QByteArray("a\n"));
        QVERIFY(tree.create(conf, "", false).contains("error"));
        QVERIFY(tree.create(conf, "x/y", false).contains("error"));
        QVERIFY(tree.create(conf, "..", true).contains("error"));

        QCOMPARE(tree.create(conf, "new.conf", false).value("path").toString(), conf + "/new.conf");
        QVERIFY(QFileInfo(dir.filePath("conf/new.conf")).isFile());
        QCOMPARE(tree.create(conf, "sub", true).value("path").toString(), conf + "/sub");
        QVERIFY(QFileInfo(dir.filePath("conf/sub")).isDir());
        QCOMPARE(names(tree), QStringList({"conf", "sub", "a.conf", "new.conf", "top.lua"}));
    }

    void renamesAndDuplicates()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("conf/inner");
        write(dir.filePath("conf/a.conf"), "a\n");
        write(dir.filePath("conf/inner/x.lua"), "x\n");
        write(dir.filePath("b.lua"), "b\n");
        write(dir.filePath(".zshrc"), "z\n");

        FileTree tree;
        tree.setRoot(dir.path());
        tree.expand(0);
        tree.expand(1);
        QCOMPARE(names(tree), QStringList({"conf", "inner", "x.lua", "a.conf", "b.lua"}));

        // A folder keeps its open folders under the new name.
        const QString conf = QDir::cleanPath(dir.filePath("conf"));
        QCOMPARE(tree.rename(conf, "configs").value("path").toString(), QDir::cleanPath(dir.filePath("configs")));
        QCOMPARE(names(tree), QStringList({"configs", "inner", "x.lua", "a.conf", "b.lua"}));
        // Never over another, and only a plain name.
        QVERIFY(tree.rename(dir.filePath("b.lua"), "configs").contains("error"));
        QVERIFY(tree.rename(dir.filePath("b.lua"), "x/y").contains("error"));
        QCOMPARE(tree.rename(dir.filePath("b.lua"), "b.lua").value("path").toString(), QDir::cleanPath(dir.filePath("b.lua")));

        // Copies beside it, numbered past the first.
        QCOMPARE(tree.duplicate(dir.filePath("b.lua")).value("path").toString(), QDir::cleanPath(dir.filePath("b copy.lua")));
        QCOMPARE(tree.duplicate(dir.filePath("b.lua")).value("path").toString(), QDir::cleanPath(dir.filePath("b copy 2.lua")));
        QCOMPARE(read(dir.filePath("b copy 2.lua")), QByteArray("b\n"));
        QCOMPARE(tree.duplicate(dir.filePath(".zshrc")).value("path").toString(), QDir::cleanPath(dir.filePath(".zshrc copy")));
        // A folder whole.
        QCOMPARE(tree.duplicate(dir.filePath("configs")).value("path").toString(), QDir::cleanPath(dir.filePath("configs copy")));
        QCOMPARE(read(dir.filePath("configs copy/inner/x.lua")), QByteArray("x\n"));
        QCOMPARE(read(dir.filePath("configs/inner/x.lua")), QByteArray("x\n"));
        QVERIFY(tree.duplicate(dir.filePath("missing")).contains("error"));
    }

    // A link duplicates as a copy of its file, so editing the copy can't
    // change the original.
    void duplicatesALinksFileNotTheLink()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("root");
        write(dir.filePath("real.lua"), "real\n");
        QVERIFY(QFile::link(dir.filePath("real.lua"), dir.filePath("root/linked.lua")));
        QVERIFY(QFile::link(dir.filePath("gone.lua"), dir.filePath("root/dangling.lua")));
        FileTree tree;
        tree.setRoot(dir.filePath("root"));
        const QString copy = tree.duplicate(dir.filePath("root/linked.lua")).value("path").toString();
        QCOMPARE(copy, QDir::cleanPath(dir.filePath("root/linked copy.lua")));
        QVERIFY(!QFileInfo(copy).isSymLink());
        QCOMPARE(read(copy), QByteArray("real\n"));
        QVERIFY(tree.duplicate(dir.filePath("root/dangling.lua")).contains("error"));
        // A link to a folder the copy would land in can't copy itself.
        QVERIFY(QFile::link(dir.filePath("root"), dir.filePath("root/up")));
        QVERIFY(tree.duplicate(dir.filePath("root/up")).contains("error"));
        QVERIFY(!QFileInfo::exists(dir.filePath("root/up copy")));
    }

    // Another file never brings the last one's edits back with Ctrl+Z, even
    // when its text is the same.
    void openingAnotherFileForgetsTheUndoHistory()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nTextEdit { textFormat: TextEdit.PlainText }", {});
        std::unique_ptr<QQuickItem> edit(qobject_cast<QQuickItem *>(component.create()));
        QVERIFY(edit);
        QTemporaryDir dir;
        write(dir.filePath("a.conf"), "a");
        write(dir.filePath("b.lua"), "xa");
        Document doc;
        doc.attach(edit.get());
        QVERIFY(doc.open(dir.filePath("a.conf")));
        QTextDocument *text = edit->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        QTextCursor cursor(text);
        cursor.insertText("x");
        QCOMPARE(text->toPlainText(), QString("xa"));
        QVERIFY(doc.open(dir.filePath("b.lua")));
        QVERIFY(!text->isUndoAvailable());
        undo(edit.get());
        QCOMPARE(text->toPlainText(), QString("xa"));
        QCOMPARE(doc.commentPrefix(), QString("--"));
    }

    // Escape on "deleted on disk" lets the file go as the banner's close
    // does: the next save recreates it.
    void dismissingADeletedFileLetsItGo()
    {
        QTemporaryDir dir;
        write(dir.filePath("x.conf"), "x\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(dir.filePath("x.conf")));
        QFile::remove(dir.filePath("x.conf"));
        QTRY_COMPARE(doc.problem(), QString("DeletedOnDisk"));
        doc.dismissProblem();
        QCOMPARE(doc.problem(), QString("None"));
        append(&text, "y\n");
        QVERIFY(doc.save());
        QCOMPARE(read(dir.filePath("x.conf")), QByteArray("x\ny\n"));
    }

    void followsAMovedFile()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("into");
        write(dir.filePath("x.lua"), "-- x\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(dir.filePath("x.lua")));
        append(&text, "edit\n");

        QVERIFY(QDir().rename(dir.filePath("x.lua"), dir.filePath("into/x.lua")));
        doc.relocate(dir.filePath("x.lua"), dir.filePath("into/x.lua"));
        QCOMPARE(doc.path(), dir.filePath("into/x.lua"));
        QVERIFY(doc.modified());
        QCOMPARE(doc.commentPrefix(), QString("--"));

        // A new extension, a new language.
        QVERIFY(QDir().rename(dir.filePath("into/x.lua"), dir.filePath("into/x.conf")));
        doc.relocate(dir.filePath("into/x.lua"), dir.filePath("into/x.conf"));
        QCOMPARE(doc.commentPrefix(), QString("#"));
        QVERIFY(QDir().rename(dir.filePath("into/x.conf"), dir.filePath("into/x.lua")));
        doc.relocate(dir.filePath("into/x.conf"), dir.filePath("into/x.lua"));
        QVERIFY(doc.save());
        QCOMPARE(read(dir.filePath("into/x.lua")), QByteArray("-- x\nedit\n"));
        QVERIFY(!QFileInfo::exists(dir.filePath("x.lua")));
    }

    void cleansOpenedAndRelocatedPaths()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("sub");
        const QString cleanA = QDir::cleanPath(dir.filePath("a.conf"));
        const QString cleanB = QDir::cleanPath(dir.filePath("b.conf"));
        const QString cleanC = QDir::cleanPath(dir.filePath("c.conf"));
        write(cleanA, "a = 1\n");

        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(dir.path() + "/./a.conf"));
        QCOMPARE(doc.path(), cleanA);
        QVERIFY(doc.open(dir.path() + "/sub/../a.conf"));
        QCOMPARE(doc.path(), cleanA);

        QVERIFY(QDir().rename(cleanA, cleanB));
        doc.relocate(dir.path() + "/./a.conf", dir.path() + "/./b.conf");
        QCOMPARE(doc.path(), cleanB);

        QVERIFY(doc.saveAsUrl(QUrl::fromLocalFile(dir.path() + "/./c.conf")));
        QCOMPARE(doc.path(), cleanC);
        QCOMPARE(read(cleanC), QByteArray("a = 1\n"));

        // `..` across a directory symlink resolves through the symlink first,
        // matching POSIX rather than lexically collapsing `link/..`.
        QDir(dir.path()).mkpath("work");
        QDir(dir.path()).mkpath("data/sub");
        write(dir.filePath("work/target.conf"), "wrong\n");
        write(dir.filePath("data/target.conf"), "right\n");
        QVERIFY(QFile::link(dir.filePath("data/sub"), dir.filePath("work/link")));
        QVERIFY(doc.open(dir.path() + "/work/link/../target.conf"));
        QCOMPARE(doc.path(), QFileInfo(dir.filePath("data/target.conf")).canonicalFilePath());
        QCOMPARE(text.toPlainText(), QString("right\n"));
        // `..` through a missing directory must not collapse into an existing file.
        QVERIFY(!doc.open(dir.path() + "/work/missing/../target.conf"));
        QCOMPARE(doc.problem(), QString("NotFound"));
    }

    void rehighlightsIdenticalTextWithNbsp()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nTextEdit { textFormat: TextEdit.PlainText }", {});
        std::unique_ptr<QQuickItem> edit(qobject_cast<QQuickItem *>(component.create()));
        QVERIFY(edit);

        QTemporaryDir dir;
        const QByteArray bytes = QByteArray("# a\xC2\xA0" "b\n");
        write(dir.filePath("a.conf"), bytes);
        write(dir.filePath("b.lua"), bytes);

        Document doc;
        doc.attach(edit.get());
        QTextDocument *text = edit->property("textDocument").value<QQuickTextDocument *>()->textDocument();
        QVERIFY(doc.open(dir.filePath("a.conf")));
        QVERIFY(!text->firstBlock().layout()->formats().isEmpty());
        QVERIFY(text->firstBlock().layout()->formats().first().format.fontItalic());

        QVERIFY(doc.open(dir.filePath("b.lua")));
        QCOMPARE(doc.language(), QString("lua"));
        QVERIFY(text->firstBlock().layout()->formats().isEmpty());
    }

    void fileTreeIndexOfEmptyAndDuplicateRootSymlink()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("root/sub");
        const QString oldCwd = QDir::currentPath();
        QVERIFY(QDir::setCurrent(dir.filePath("root/sub")));
        FileTree tree;
        tree.setRoot(dir.filePath("root"));
        QVERIFY(tree.indexOf(dir.filePath("root/sub")) >= 0);
        QCOMPARE(tree.indexOf(""), -1);
        QVERIFY(QDir::setCurrent(oldCwd));

        QVERIFY(QFile::link("/", dir.filePath("root/slash")));
        QVERIFY(tree.duplicate(dir.filePath("root/slash")).contains("error"));
        QVERIFY(!QFileInfo::exists(dir.filePath("root/slash copy")));
    }

    // The sidebar itself, offscreen: a row dragged onto a folder moves into
    // it, and the open file follows with its edits.
    void dragsFilesIntoFolders()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("root/folder");
        write(dir.filePath("root/a.conf"), "a\n");
        write(dir.filePath("root/b.conf"), "b\n");
        write(dir.filePath("Harness.qml"),
              "import QtQuick\nimport \"file://" + QFile::encodeName(sourceFolder()) + "\"\n"
              "Item { id: win; width: 300; height: 400\n"
              "  function tint(c, a) { return Qt.rgba(c.r, c.g, c.b, a) }\n"
              "  Sidebar { objectName: \"sidebar\"; anchors.fill: parent } }\n");

        Theme theme(dir.filePath("themes.toml"), dir.filePath("managed.toml"));
        FileTree tree;
        tree.setRoot(dir.filePath("root"));
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(dir.filePath("root/a.conf")));
        append(&text, "edit\n");

        QQuickView view;
        view.engine()->rootContext()->setContextProperty("theme", &theme);
        view.engine()->rootContext()->setContextProperty("doc", &doc);
        view.engine()->rootContext()->setContextProperty("files", &tree);
        view.setSource(QUrl::fromLocalFile(dir.filePath("Harness.qml")));
        QVERIFY2(view.status() == QQuickView::Ready, qPrintable(view.errors().isEmpty() ? QString() : view.errors().first().toString()));
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCOMPARE(names(tree), QStringList({"folder", "a.conf", "b.conf"}));

        // Rows start 13px down, each twice the text size high.
        const int rowHeight = qRound(theme.textSize() * 2.0);
        auto centerOf = [&](int row) { return QPoint(60, 13 + row * rowHeight + rowHeight / 2); };
        QTest::mousePress(&view, Qt::LeftButton, {}, centerOf(1));
        for (int step = 1; step <= 10; ++step) {
            const QPoint at = centerOf(1) + (centerOf(0) - centerOf(1)) * step / 10;
            QMouseEvent move(QEvent::MouseMove, at, view.mapToGlobal(at), Qt::NoButton, Qt::LeftButton, {});
            QGuiApplication::sendEvent(&view, &move);
            QTest::qWait(10);
            // Another program adds a file mid-drag: the list refreshes
            // under it, and the drag carries on.
            if (step == 5) {
                write(dir.filePath("root/z.conf"), "");
                QTRY_COMPARE(names(tree), QStringList({"folder", "a.conf", "b.conf", "z.conf"}));
            }
        }
        QTest::mouseRelease(&view, Qt::LeftButton, {}, centerOf(0));

        QTRY_VERIFY(QFileInfo::exists(dir.filePath("root/folder/a.conf")));
        QVERIFY(!QFileInfo::exists(dir.filePath("root/a.conf")));
        QCOMPARE(doc.path(), dir.filePath("root/folder/a.conf"));
        QVERIFY(doc.modified());
        QCOMPARE(names(tree), QStringList({"folder", "a.conf", "b.conf", "z.conf"}));
        QCOMPARE(tree.pathAt(1), QDir::cleanPath(dir.filePath("root/folder/a.conf")));
    }

    // The sidebar's keys, offscreen: typing jumps, and Delete asks.
    void sidebarKeys()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("root");
        for (const char *name : {"autostart.lua", "bindings.lua", "bluetooth.conf", "input.lua"})
            write(dir.filePath(QString("root/") + name), "");
        write(dir.filePath("Harness.qml"),
              "import QtQuick\nimport \"file://" + QFile::encodeName(sourceFolder()) + "\"\n"
              "Item { id: win; width: 300; height: 400; property string asked\n"
              "  function tint(c, a) { return Qt.rgba(c.r, c.g, c.b, a) }\n"
              "  Sidebar { id: bar; objectName: \"sidebar\"; anchors.fill: parent\n"
              "    onDeleteRequested: function(path) { win.asked = path } }\n"
              "  Component.onCompleted: bar.focusTree() }\n");

        Theme theme(dir.filePath("themes.toml"), dir.filePath("managed.toml"));
        FileTree tree;
        tree.setRoot(dir.filePath("root"));
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);

        QQuickView view;
        view.engine()->rootContext()->setContextProperty("theme", &theme);
        view.engine()->rootContext()->setContextProperty("doc", &doc);
        view.engine()->rootContext()->setContextProperty("files", &tree);
        view.setSource(QUrl::fromLocalFile(dir.filePath("Harness.qml")));
        QVERIFY(view.status() == QQuickView::Ready);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QObject *sidebar = view.rootObject()->findChild<QObject *>("sidebar");
        QVERIFY(sidebar);
        QTRY_VERIFY(sidebar->property("treeFocused").toBool());

        // The same letter again steps to the next name it starts.
        QTest::keyClick(&view, Qt::Key_B);
        QCOMPARE(sidebar->property("currentPath").toString(), QDir::cleanPath(dir.filePath("root/bindings.lua")));
        QTest::keyClick(&view, Qt::Key_B);
        QCOMPARE(sidebar->property("currentPath").toString(), QDir::cleanPath(dir.filePath("root/bluetooth.conf")));
        QTest::qWait(900);
        QTest::keyClick(&view, Qt::Key_I);
        QTRY_COMPARE(sidebar->property("currentPath").toString(), QDir::cleanPath(dir.filePath("root/input.lua")));
        pressDelete(&view);
        QCOMPARE(view.rootObject()->property("asked").toString(), QDir::cleanPath(dir.filePath("root/input.lua")));
        QVERIFY(QFileInfo::exists(dir.filePath("root/input.lua")));
    }

    // A moved relative link points somewhere else: Save asks rather than
    // writing to that other file.
    void aMovedLinkStillAsksBeforeSaving()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("into");
        write(dir.filePath("real.conf"), "same\n");
        write(dir.filePath("into/real.conf"), "same\n");
        QVERIFY(QFile::link("real.conf", dir.filePath("link.conf")));
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(dir.filePath("link.conf")));
        append(&text, "edit\n");

        QVERIFY(QDir().rename(dir.filePath("link.conf"), dir.filePath("into/link.conf")));
        doc.relocate(dir.filePath("link.conf"), dir.filePath("into/link.conf"));
        QVERIFY(!doc.save());
        QCOMPARE(doc.problem(), QString("Retargeted"));
        QCOMPARE(read(dir.filePath("into/real.conf")), QByteArray("same\n"));
        QCOMPARE(read(dir.filePath("real.conf")), QByteArray("same\n"));
    }

    // A folder moved with both a link and its file in it: still the same
    // file, so Save writes it without asking.
    void aLinkMovedWithItsFileStillSaves()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("configs");
        QDir(dir.path()).mkpath("into");
        write(dir.filePath("configs/real.conf"), "a\n");
        QVERIFY(QFile::link("real.conf", dir.filePath("configs/link.conf")));
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(dir.filePath("configs/link.conf")));
        append(&text, "b\n");

        QVERIFY(QDir().rename(dir.filePath("configs"), dir.filePath("into/configs")));
        doc.relocate(dir.filePath("configs"), dir.filePath("into/configs"));
        QCOMPARE(doc.path(), dir.filePath("into/configs/link.conf"));
        QVERIFY2(doc.save(), qPrintable(doc.problem()));
        QCOMPARE(read(dir.filePath("into/configs/real.conf")), QByteArray("a\nb\n"));
        QVERIFY(QFileInfo(dir.filePath("into/configs/link.conf")).isSymLink());
    }

    void revealsUnderTheRootFolder()
    {
        FileTree tree;
        tree.setRoot("/");
        QVERIFY(tree.reveal("/etc/hostname") >= 0 || !QFileInfo::exists("/etc/hostname"));
        QVERIFY(tree.indexOf("/etc") >= 0);
        QCOMPARE(tree.folderAt(tree.indexOf("/etc")), QString("/etc"));
    }

    // The whole window, offscreen, as main.cpp sets it up: the flows across
    // the editor, the sidebar and the dialogs.

    void openingAFolderShowsItsFilesWithTheKeysInThem()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("", "root"));
        QVERIFY(textbook.window->property("sidebarVisible").toBool());
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        QVERIFY(textbook.item("pickAFile")->property("visible").toBool());
    }

    void ctrlBAndCtrlTabMoveTheKeys()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        QVERIFY(!textbook.window->property("sidebarVisible").toBool());

        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QVERIFY(textbook.window->property("sidebarVisible").toBool());
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        // On the open file.
        QCOMPARE(textbook.sidebar()->property("currentPath").toString(), textbook.path("root/b.conf"));
        QVERIFY(!textbook.item("pickAFile")->property("visible").toBool());

        textbook.key(Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(!textbook.sidebar()->property("treeFocused").toBool());
        QVERIFY(textbook.editorFocused());
        textbook.key(Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());

        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QVERIFY(!textbook.window->property("sidebarVisible").toBool());
        QTRY_VERIFY(textbook.editorFocused());
        // Without the files, Ctrl+Tab leaves the keys where they are.
        textbook.key(Qt::Key_Tab, Qt::ControlModifier);
        QVERIFY(!textbook.window->property("sidebarVisible").toBool());
        QVERIFY(textbook.editorFocused());
    }

    // Opening another file from the files asks about unsaved changes
    // first, and the question has the keys.
    void openingFromTheFilesAsksAboutUnsavedChanges()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        textbook.type("x");
        QVERIFY(textbook.doc.modified());
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_A);
        textbook.key(Qt::Key_Return);
        QTRY_VERIFY(textbook.item("unsaved")->property("opened").toBool());
        // Enter saves.
        textbook.key(Qt::Key_Return);
        QTRY_COMPARE(textbook.doc.path(), textbook.path("root/a.conf"));
        QCOMPARE(read(textbook.path("root/b.conf")), QByteArray("xb\n"));
        QTRY_VERIFY(textbook.editorFocused());
    }

    // Ctrl+H: hidden files in the files, find and replace in the text.
    void ctrlHDependsOnWhereTheKeysAre()
    {
        TextbookWindow textbook;
        write(textbook.path("root/.hidden"), "");
        QVERIFY(textbook.load("root/b.conf", ""));
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        QVERIFY(!textbook.files.showHidden());
        textbook.key(Qt::Key_H, Qt::ControlModifier);
        QVERIFY(textbook.files.showHidden());
        QVERIFY(textbook.files.indexOf(textbook.path("root/.hidden")) >= 0);
        QVERIFY(!textbook.item("findBar")->property("visible").toBool());

        textbook.key(Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(textbook.editorFocused());
        textbook.key(Qt::Key_H, Qt::ControlModifier);
        QVERIFY(textbook.files.showHidden());
        QTRY_VERIFY(textbook.item("findBar")->property("visible").toBool());
    }

    // F2 renames, and the open file follows with its edits.
    void f2RenamesAndTheOpenFileFollows()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        textbook.type("x");
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_F2);
        QTRY_VERIFY(textbook.item("namePrompt")->property("opened").toBool());
        // Typing replaces the name before the extension.
        textbook.type("c");
        textbook.key(Qt::Key_Return);
        QTRY_COMPARE(textbook.doc.path(), textbook.path("root/c.conf"));
        QVERIFY(!QFileInfo::exists(textbook.path("root/b.conf")));
        QVERIFY(textbook.doc.modified());
        textbook.key(Qt::Key_S, Qt::ControlModifier);
        QTRY_COMPARE(read(textbook.path("root/c.conf")), QByteArray("xb\n"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
    }

    // Alt+Enter opens the row's menu: Rename, Duplicate, Delete.
    void altEnterOpensTheRowMenu()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("", "root"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_A);
        textbook.key(Qt::Key_Return, Qt::AltModifier);
        QTRY_VERIFY(textbook.item("rowMenu")->property("opened").toBool());
        // Rename is already picked; Down to Duplicate.
        QCOMPARE(textbook.item("rowMenu")->property("currentIndex").toInt(), 0);
        textbook.key(Qt::Key_Down);
        textbook.key(Qt::Key_Return);
        QTRY_VERIFY(QFileInfo::exists(textbook.path("root/a copy.conf")));
        QTRY_VERIFY(!textbook.item("rowMenu")->property("opened").toBool());
        QTRY_COMPARE(textbook.sidebar()->property("currentPath").toString(), textbook.path("root/a copy.conf"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
    }

    // Ctrl+F and Ctrl+H open the find bar in their mode, switch it, or
    // close it when it's already what's open.
    void ctrlFAndCtrlHToggleTheFindBar()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        QObject *bar = textbook.item("findBar");
        textbook.key(Qt::Key_F, Qt::ControlModifier);
        QVERIFY(bar->property("visible").toBool());
        QVERIFY(!bar->property("replacing").toBool());
        textbook.key(Qt::Key_F, Qt::ControlModifier);
        QVERIFY(!bar->property("visible").toBool());
        QTRY_VERIFY(textbook.editorFocused());

        textbook.key(Qt::Key_H, Qt::ControlModifier);
        QVERIFY(bar->property("visible").toBool());
        QVERIFY(bar->property("replacing").toBool());
        // Ctrl+F from replace narrows to find; Ctrl+H again widens.
        textbook.key(Qt::Key_F, Qt::ControlModifier);
        QVERIFY(bar->property("visible").toBool());
        QVERIFY(!bar->property("replacing").toBool());
        textbook.key(Qt::Key_H, Qt::ControlModifier);
        QVERIFY(bar->property("replacing").toBool());
        textbook.key(Qt::Key_H, Qt::ControlModifier);
        QVERIFY(!bar->property("visible").toBool());
        QTRY_VERIFY(textbook.editorFocused());
    }

    // Page Up and Page Down, in the text and in the files.
    void pageUpAndDownMoveAScreenful()
    {
        TextbookWindow textbook;
        QByteArray lines;
        for (int i = 1; i <= 400; ++i)
            lines += "line " + QByteArray::number(i) + "\n";
        write(textbook.path("root/long.conf"), lines);
        for (int i = 0; i < 60; ++i)
            write(textbook.path(QString("root/file%1.conf").arg(i, 2, 10, QChar('0'))), "");
        QVERIFY(textbook.load("root/long.conf", ""));
        QObject *editor = textbook.item("editorView");
        QCOMPARE(editor->property("currentLine").toInt(), 1);

        textbook.key(Qt::Key_PageDown);
        const int afterOne = editor->property("currentLine").toInt();
        QVERIFY2(afterOne > 10, qPrintable(QString::number(afterOne)));
        textbook.key(Qt::Key_PageDown);
        QVERIFY(editor->property("currentLine").toInt() > afterOne);
        QVERIFY(editor->property("firstLine").toInt() > 1);
        textbook.key(Qt::Key_PageUp);
        QCOMPARE(editor->property("currentLine").toInt(), afterOne);
        textbook.key(Qt::Key_PageUp);
        QCOMPARE(editor->property("currentLine").toInt(), 1);
        QVERIFY(!textbook.doc.modified());

        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        // Laid out a frame after it shows.
        QTRY_VERIFY(textbook.item("fileList")->property("height").toReal() > 200);
        textbook.key(Qt::Key_Home);
        const QString top = textbook.sidebar()->property("currentPath").toString();
        textbook.key(Qt::Key_PageDown);
        const QString paged = textbook.sidebar()->property("currentPath").toString();
        QVERIFY(paged != top);
        QVERIFY(textbook.files.indexOf(paged) > 5);
        textbook.key(Qt::Key_PageUp);
        QCOMPARE(textbook.sidebar()->property("currentPath").toString(), top);
    }

    // The line numbers are a fixed set, re-used as the text scrolls, rather
    // than rebuilt whenever the count of lines on screen changes.
    void lineNumbersAreReusedWhileScrolling()
    {
        TextbookWindow textbook;
        QByteArray lines;
        for (int i = 0; i < 400; ++i)
            lines += i % 3 ? "short\n" : QByteArray(400, 'w') + "\n";
        write(textbook.path("root/long.conf"), lines);
        QVERIFY(textbook.load("root/long.conf", ""));
        QObject *numbers = textbook.item("lineNumbers");
        QObject *editor = textbook.item("editorView");
        const int count = numbers->property("count").toInt();
        QVERIFY(count > 5);
        QSignalSpy rebuilt(numbers, SIGNAL(countChanged()));
        for (int i = 0; i < 6; ++i) {
            textbook.key(Qt::Key_PageDown);
            // The first number is the first line on screen.
            QQuickItem *first = nullptr;
            QVERIFY(QMetaObject::invokeMethod(numbers, "itemAt", Q_RETURN_ARG(QQuickItem *, first), Q_ARG(int, 0)));
            QCOMPARE(first->property("text").toString(), QString::number(editor->property("firstLine").toInt()));
        }
        QCOMPARE(rebuilt.count(), 0);
        QCOMPARE(numbers->property("count").toInt(), count);
        QVERIFY(editor->property("firstLine").toInt() > 1);
    }

    // Scrolled away from the cursor, a narrower window rewraps the text but
    // keeps the line at the top, rather than jumping back to the cursor.
    void rewrappingKeepsTheTopLineWhenScrolledAway()
    {
        TextbookWindow textbook;
        QByteArray lines;
        for (int i = 0; i < 300; ++i)
            lines += "line " + QByteArray::number(i) + ' ' + QByteArray(70 + i * 7 % 60, 'x') + '\n';
        write(textbook.path("root/long.conf"), lines);
        QVERIFY(textbook.load("root/long.conf", ""));
        QObject *editor = textbook.item("editorView");
        QObject *flick = textbook.item("editorFlick");
        flick->setProperty("contentY", 3000);
        const int top = editor->property("firstLine").toInt();
        QVERIFY(top > 20);
        const qreal width = flick->property("width").toReal();
        textbook.window->setWidth(textbook.window->width() - 6);
        QTRY_VERIFY(flick->property("width").toReal() < width);
        QTRY_COMPARE(editor->property("firstLine").toInt(), top);
        textbook.window->setWidth(560);
        QTRY_VERIFY(flick->property("width").toReal() < 560);
        QTRY_COMPARE(editor->property("firstLine").toInt(), top);
    }

    // A cursor in view stays in view as a narrower window wraps its line
    // further down.
    void rewrappingKeepsACursorInView()
    {
        TextbookWindow textbook;
        QByteArray lines;
        for (int i = 0; i < 300; ++i)
            lines += "line " + QByteArray::number(i) + ' ' + QByteArray(70 + i * 7 % 60, 'x') + '\n';
        write(textbook.path("root/long.conf"), lines);
        QVERIFY(textbook.load("root/long.conf", ""));
        auto *area = qobject_cast<QQuickItem *>(textbook.item("editorView")->property("area").value<QObject *>());
        QObject *flick = textbook.item("editorFlick");
        auto inView = [&] {
            const QRectF cursor = area->property("cursorRectangle").toRectF();
            const qreal top = flick->property("contentY").toReal();
            return cursor.top() >= top && cursor.bottom() <= top + flick->property("height").toReal();
        };
        int position = 0;
        QVERIFY(QMetaObject::invokeMethod(area, "positionAt", Q_RETURN_ARG(int, position), Q_ARG(qreal, 0), Q_ARG(qreal, flick->property("height").toReal() - 40)));
        area->setProperty("cursorPosition", position);
        QVERIFY(inView());
        textbook.window->setWidth(560);
        QTRY_VERIFY(flick->property("width").toReal() < 560);
        QTest::qWait(50);
        QVERIFY(inView());
    }

    // A file opened at a line stays at that line when the window then
    // takes its tiled size, which rewraps the text.
    void openingAtALineSurvivesTheFirstResize()
    {
        TextbookWindow textbook;
        QByteArray lines;
        for (int i = 0; i < 300; ++i)
            lines += "line " + QByteArray::number(i) + ' ' + QByteArray(70 + i * 7 % 60, 'x') + '\n';
        write(textbook.path("root/long.conf"), lines);
        textbook.startLine = 250;
        QVERIFY(textbook.load("root/long.conf", ""));
        QObject *editor = textbook.item("editorView");
        QObject *flick = textbook.item("editorFlick");
        auto shows250 = [&] {
            return editor->property("firstLine").toInt() <= 250 && editor->property("lastLine").toInt() >= 250;
        };
        QCOMPARE(editor->property("currentLine").toInt(), 250);
        QTRY_VERIFY(shows250());
        const qreal width = flick->property("width").toReal();
        textbook.window->setWidth(textbook.window->width() - 6);
        QTRY_VERIFY(flick->property("width").toReal() < width);
        QTest::qWait(50);
        QVERIFY2(shows250(), qPrintable(QString("first %1 last %2").arg(editor->property("firstLine").toInt()).arg(editor->property("lastLine").toInt())));
        textbook.window->setWidth(560);
        QTRY_VERIFY(flick->property("width").toReal() < 560);
        QTest::qWait(50);
        QVERIFY2(shows250(), qPrintable(QString("first %1 last %2").arg(editor->property("firstLine").toInt()).arg(editor->property("lastLine").toInt())));
    }

    // Paging keeps its column across a short line, and its place on screen.
    void pagingKeepsItsColumnAndPlace()
    {
        TextbookWindow textbook;
        // Every line but the first empty, so a page always lands on one.
        QByteArray lines = "0123456789\n" + QByteArray(300, '\n');
        write(textbook.path("root/long.conf"), lines);
        QVERIFY(textbook.load("root/long.conf", ""));
        QObject *editor = textbook.item("editorView");
        auto *area = qobject_cast<QQuickItem *>(editor->property("area").value<QObject *>());
        for (int i = 0; i < 8; ++i)
            textbook.key(Qt::Key_Right);
        QCOMPARE(area->property("cursorPosition").toInt(), 8);

        // Down twice, then up twice: back to the same column, wherever the
        // pages landed on the way.
        QObject *flick = textbook.item("editorFlick");
        auto onScreen = [&] { return area->property("cursorRectangle").toRectF().y() - flick->property("contentY").toReal(); };
        textbook.key(Qt::Key_PageDown);
        const int line = editor->property("currentLine").toInt();
        const qreal place = onScreen();
        // The cursor keeps its place on screen, page after page.
        for (int i = 0; i < 3; ++i) {
            textbook.key(Qt::Key_PageDown);
            QCOMPARE(onScreen(), place);
        }
        QVERIFY(editor->property("currentLine").toInt() > line);
        textbook.key(Qt::Key_PageUp);
        textbook.key(Qt::Key_PageUp);
        textbook.key(Qt::Key_PageUp);
        textbook.key(Qt::Key_PageUp);
        QCOMPARE(area->property("cursorPosition").toInt(), 8);
    }

    void shrinkingWindowKeepsCaretInView()
    {
        TextbookWindow textbook;
        write(textbook.path("root/long.conf"), QByteArray(200, '\n'));
        QVERIFY(textbook.load("root/long.conf", ""));
        QObject *area = textbook.item("editorView")->property("area").value<QObject *>();
        QObject *flick = textbook.item("editorFlick");
        area->setProperty("cursorPosition", 150);
        auto caretInView = [&] {
            const QRectF cursor = area->property("cursorRectangle").toRectF();
            const qreal top = flick->property("contentY").toReal();
            return cursor.top() >= top && cursor.bottom() <= top + flick->property("height").toReal();
        };
        QTRY_VERIFY(caretInView());
        textbook.window->setHeight(320);
        QTRY_VERIFY(flick->property("height").toReal() <= 320);
        QTRY_VERIFY(caretInView());
        QCOMPARE(area->property("cursorPosition").toInt(), 150);

        textbook.window->setHeight(720);
        QTRY_VERIFY(flick->property("height").toReal() > 320);
        flick->setProperty("contentY", 0);
        QVERIFY(!caretInView());
        textbook.window->setHeight(320);
        QTRY_VERIFY(flick->property("height").toReal() <= 320);
        QCOMPARE(flick->property("contentY").toReal(), 0);
    }

    void narrowingWindowKeepsUnwrappedCaretInView()
    {
        TextbookWindow textbook;
        write(textbook.path("root/long.conf"), QByteArray(400, 'w'));
        QVERIFY(textbook.load("root/long.conf", ""));
        textbook.key(Qt::Key_Z, Qt::AltModifier);
        QVERIFY(!textbook.item("editorView")->property("wrap").toBool());
        QObject *area = textbook.item("editorView")->property("area").value<QObject *>();
        QObject *flick = textbook.item("editorFlick");
        area->setProperty("cursorPosition", 200);
        auto caretInView = [&] {
            const QRectF cursor = area->property("cursorRectangle").toRectF();
            const qreal left = flick->property("contentX").toReal();
            return cursor.left() >= left && cursor.right() <= left + flick->property("width").toReal();
        };
        QTRY_VERIFY(caretInView());
        textbook.window->setWidth(500);
        QTRY_VERIFY(flick->property("width").toReal() <= 500);
        QTRY_VERIFY(caretInView());

        textbook.window->setWidth(900);
        QTRY_VERIFY(flick->property("width").toReal() > 500);
        flick->setProperty("contentX", 100);
        QVERIFY(!caretInView());
        textbook.window->setWidth(500);
        QTRY_VERIFY(flick->property("width").toReal() <= 500);
        QCOMPARE(flick->property("contentX").toReal(), 100);
    }

    // A caret put back in view without scrolling, as a click does, counts
    // as in view again.
    void shrinkingKeepsACaretMovedBackIntoView()
    {
        TextbookWindow textbook;
        write(textbook.path("root/long.conf"), QByteArray(300, '\n'));
        QVERIFY(textbook.load("root/long.conf", ""));
        auto *area = qobject_cast<QQuickItem *>(textbook.item("editorView")->property("area").value<QObject *>());
        QObject *flick = textbook.item("editorFlick");
        flick->setProperty("contentY", 2000);
        const qreal height = flick->property("height").toReal();
        int position = 0;
        QVERIFY(QMetaObject::invokeMethod(area, "positionAt", Q_RETURN_ARG(int, position), Q_ARG(qreal, 0), Q_ARG(qreal, 2000 + height - 40)));
        area->setProperty("cursorPosition", position);
        QCOMPARE(flick->property("contentY").toReal(), 2000);
        textbook.window->setHeight(textbook.window->height() - 200);
        QTRY_VERIFY(flick->property("height").toReal() < height);
        const QRectF cursor = area->property("cursorRectangle").toRectF();
        const qreal top = flick->property("contentY").toReal();
        QVERIFY(cursor.top() >= top && cursor.bottom() <= top + flick->property("height").toReal());
    }

    // A resize that leaves the place where it was scrolls nothing, so it
    // doesn't stop a flick on its way.
    void resizingLeavesAFlickGoing()
    {
        TextbookWindow textbook;
        QByteArray lines;
        for (int i = 0; i < 3000; ++i)
            lines += "line " + QByteArray::number(i) + '\n';
        write(textbook.path("root/long.conf"), lines);
        QVERIFY(textbook.load("root/long.conf", ""));
        QObject *flick = textbook.item("editorFlick");
        flick->setProperty("contentY", 3000);
        QVERIFY(QMetaObject::invokeMethod(flick, "flick", Q_ARG(qreal, 0), Q_ARG(qreal, -3000)));
        QTRY_VERIFY(flick->property("flicking").toBool());
        const qreal height = flick->property("height").toReal();
        textbook.window->setHeight(textbook.window->height() - 40);
        QTRY_VERIFY(flick->property("height").toReal() < height);
        QVERIFY(flick->property("flicking").toBool());
        const qreal y = flick->property("contentY").toReal();
        QTRY_VERIFY(flick->property("contentY").toReal() > y);
    }

    // A file too large to open, opened anyway, starts at its top: turning
    // editable doesn't send the cursor to the end.
    void openingALargeFileAnywayStartsAtTheTop()
    {
        TextbookWindow textbook;
        QByteArray big;
        while (big.size() <= Document::LargeFileBytes)
            big += "some = setting\n";
        write(textbook.path("root/big.conf"), big);
        QVERIFY(textbook.load("root/big.conf", ""));
        QCOMPARE(textbook.doc.problem(), QString("TooLarge"));
        textbook.doc.openAnyway();
        auto *area = qobject_cast<QQuickItem *>(textbook.item("editorView")->property("area").value<QObject *>());
        QVERIFY(!area->property("readOnly").toBool());
        QCOMPARE(area->property("cursorPosition").toInt(), 0);
        QTRY_COMPARE(textbook.item("editorFlick")->property("contentY").toReal(), 0);
    }

    // F3 and Shift+F3 step through matches.
    void f3FindsTheNextMatch()
    {
        TextbookWindow textbook;
        write(textbook.path("root/m.conf"), "x one x two x\n");
        QVERIFY(textbook.load("root/m.conf", ""));
        auto *area = qobject_cast<QQuickItem *>(textbook.item("editorView")->property("area").value<QObject *>());
        textbook.key(Qt::Key_F, Qt::ControlModifier);
        textbook.type("x");
        textbook.key(Qt::Key_Escape);
        QTRY_VERIFY(textbook.editorFocused());
        area->setProperty("cursorPosition", 0);
        textbook.key(Qt::Key_F3);
        QCOMPARE(area->property("selectionStart").toInt(), 0);
        textbook.key(Qt::Key_F3);
        QCOMPARE(area->property("selectionStart").toInt(), 6);
        textbook.key(Qt::Key_F3, Qt::ShiftModifier);
        QCOMPARE(area->property("selectionStart").toInt(), 0);
    }

    // A change in a shown folder, like saving the open file, keeps the
    // files where they were scrolled to.
    void savingKeepsTheFilesScrolled()
    {
        TextbookWindow textbook;
        for (int i = 0; i < 80; ++i)
            write(textbook.path(QString("root/f%1.conf").arg(i, 2, 10, QChar('0'))), "");
        QVERIFY(textbook.load("root/f79.conf", ""));
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.item("fileList")->property("height").toReal() > 200);
        QObject *list = textbook.item("fileList");
        // Scrolled down to the open file, the last of 82 rows.
        auto top = [&] { return list->property("originY").toReal() - list->property("topMargin").toReal(); };
        QTRY_VERIFY(list->property("contentY").toReal() > top() + 500);
        const qreal scrolled = list->property("contentY").toReal();
        textbook.key(Qt::Key_Tab, Qt::ControlModifier);
        textbook.type("x");
        textbook.key(Qt::Key_S, Qt::ControlModifier);
        QTRY_COMPARE(read(textbook.path("root/f79.conf")), QByteArray("x"));
        // Past the watcher's pause, the rows refresh in place.
        QTest::qWait(400);
        QCOMPARE(list->property("contentY").toReal(), scrolled);
        QCOMPARE(textbook.sidebar()->property("currentPath").toString(), textbook.path("root/f79.conf"));
    }

    // A reload from disk doesn't reopen folders or move the keys.
    void aReloadLeavesTheFilesAlone()
    {
        TextbookWindow textbook;
        QDir(textbook.path("root")).mkpath("sub");
        write(textbook.path("root/sub/c.conf"), "c\n");
        // Opened from the files, a folder up: sub, a.conf, b.conf.
        QVERIFY(textbook.load("", "root"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_Right);
        textbook.key(Qt::Key_Down);
        textbook.key(Qt::Key_Return);
        QTRY_COMPARE(textbook.doc.path(), textbook.path("root/sub/c.conf"));
        const int sub = textbook.files.indexOf(textbook.path("root/sub"));
        QVERIFY(textbook.files.isExpanded(sub));
        textbook.key(Qt::Key_Tab, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_Left);
        textbook.key(Qt::Key_Left);
        QVERIFY(!textbook.files.isExpanded(sub));
        replace(textbook.path("root/sub/c.conf"), "changed\n");
        QTRY_COMPARE(textbook.doc.textDocument()->toPlainText(), QString("changed\n"));
        QTest::qWait(300);
        QVERIFY(!textbook.files.isExpanded(textbook.files.indexOf(textbook.path("root/sub"))));
        QCOMPARE(textbook.sidebar()->property("currentPath").toString(), textbook.path("root/sub"));
    }

    // The shortcuts take the keys while they show: typing changes nothing.
    void theShortcutsTakeTheKeys()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        textbook.key(Qt::Key_F1);
        QVERIFY(textbook.item("help")->property("visible").toBool());
        textbook.type("q");
        textbook.key(Qt::Key_PageDown);
        QVERIFY(!textbook.doc.modified());
        textbook.key(Qt::Key_F1);
        QVERIFY(!textbook.item("help")->property("visible").toBool());
        QTRY_VERIFY(textbook.editorFocused());

        // A shortcut that takes the keys elsewhere closes it, rather than
        // leaving it up with typing reaching the text behind.
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_F1);
        QVERIFY(textbook.item("help")->property("visible").toBool());
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.editorFocused());
        QVERIFY(!textbook.item("help")->property("visible").toBool());
        textbook.type("q");
        QVERIFY(textbook.doc.modified());
    }

    // Go to line reads numbers as they're written, grouping and all.
    void goToLineReadsGroupedNumbers()
    {
        TextbookWindow textbook;
        write(textbook.path("root/long.conf"), QByteArray(1200, '\n'));
        QVERIFY(textbook.load("root/long.conf", ""));
        textbook.key(Qt::Key_G, Qt::ControlModifier);
        textbook.type("1,000");
        textbook.key(Qt::Key_Return);
        QTRY_COMPARE(textbook.item("editorView")->property("currentLine").toInt(), 1000);
    }

    // Cancelling the unsaved question gives the keys back to the files when
    // a file was picked there.
    void cancellingTheUnsavedQuestionGoesBack()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        textbook.type("x");
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_A);
        textbook.key(Qt::Key_Return);
        QTRY_VERIFY(textbook.item("unsaved")->property("opened").toBool());
        textbook.key(Qt::Key_Escape);
        QTRY_VERIFY(!textbook.item("unsaved")->property("opened").toBool());
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        QCOMPARE(textbook.doc.path(), textbook.path("root/b.conf"));
    }

    void theWindowTitleNamesTheFileAndTheApp()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/a.conf", ""));
        QCOMPARE(textbook.window->title(), QString("a.conf — Textbook"));
        textbook.type("x");
        QCOMPARE(textbook.window->title(), QString("● a.conf — Textbook"));
    }

    void anUntitledDocumentNeverAsksForAFile()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("", ""));
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QVERIFY(textbook.window->property("sidebarVisible").toBool());
        QVERIFY(!textbook.item("pickAFile")->property("visible").toBool());
    }

    // An untitled document with nothing in it has nothing to lose, even
    // after typing and erasing, so opening a file asks nothing.
    void anEmptyUntitledDocumentIsNotUnsaved()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("", "root"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.editorFocused());
        textbook.type("x");
        QVERIFY(textbook.doc.modified());
        textbook.key(Qt::Key_Backspace);
        QVERIFY(!textbook.doc.modified());
        // Undo brings the text back, and with it something to lose.
        textbook.key(Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(textbook.doc.modified());
        textbook.key(Qt::Key_Backspace);
        QVERIFY(!textbook.doc.modified());
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_A);
        textbook.key(Qt::Key_Return);
        QTRY_COMPARE(textbook.doc.path(), textbook.path("root/a.conf"));
        QVERIFY(!textbook.item("unsaved")->property("opened").toBool());
    }

    void deleteAsksThenMovesToTheTrash()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("", "root"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_A);
        QCOMPARE(textbook.sidebar()->property("currentPath").toString(), textbook.path("root/a.conf"));
        pressDelete(textbook.window);
        QTRY_VERIFY(textbook.item("deleteConfirm")->property("opened").toBool());
        QVERIFY(QFileInfo::exists(textbook.path("root/a.conf")));
        textbook.key(Qt::Key_Return);
        QTRY_VERIFY(!QFileInfo::exists(textbook.path("root/a.conf")));
        QVERIFY(QFileInfo::exists(textbook.path("data/Trash/files/a.conf")));

        // Escape keeps it.
        textbook.key(Qt::Key_B);
        pressDelete(textbook.window);
        QTRY_VERIFY(textbook.item("deleteConfirm")->property("opened").toBool());
        textbook.key(Qt::Key_Escape);
        QTRY_VERIFY(!textbook.item("deleteConfirm")->property("opened").toBool());
        QVERIFY(QFileInfo::exists(textbook.path("root/b.conf")));
    }

    void ctrlNNamesANewFileAndOpensIt()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("", "root"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(textbook.item("namePrompt")->property("opened").toBool());
        textbook.type("new.conf");
        textbook.key(Qt::Key_Return);
        QTRY_COMPARE(textbook.doc.path(), textbook.path("root/new.conf"));
        QVERIFY(QFileInfo(textbook.path("root/new.conf")).isFile());
        QTRY_VERIFY(textbook.editorFocused());

        // And a folder, which the keys go to.
        textbook.key(Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(textbook.item("namePrompt")->property("opened").toBool());
        textbook.type("themes");
        textbook.key(Qt::Key_Return);
        QTRY_VERIFY(QFileInfo(textbook.path("root/themes")).isDir());
        QTRY_COMPARE(textbook.sidebar()->property("currentPath").toString(), textbook.path("root/themes"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
    }

    void modalDialogsBlockWindowShortcuts()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(textbook.item("namePrompt")->property("opened").toBool());

        // Window shortcuts stay off while a modal dialog is up.
        textbook.key(Qt::Key_F, Qt::ControlModifier);
        QVERIFY(!textbook.item("findBar")->property("visible").toBool());
        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QVERIFY(textbook.window->property("sidebarVisible").toBool());
        textbook.key(Qt::Key_Slash, Qt::ControlModifier);
        QCOMPARE(textbook.doc.textDocument()->toPlainText(), QString("b\n"));
        textbook.key(Qt::Key_F1);
        QVERIFY(!textbook.item("help")->property("visible").toBool());

        textbook.key(Qt::Key_Escape);
        QTRY_VERIFY(!textbook.item("namePrompt")->property("opened").toBool());
    }

    void cancellingUnsavedAfterCtrlNReturnsFocusToSidebar()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/b.conf", ""));
        textbook.type("x");
        QVERIFY(textbook.doc.modified());

        textbook.key(Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        textbook.key(Qt::Key_N, Qt::ControlModifier);
        QTRY_VERIFY(textbook.item("namePrompt")->property("opened").toBool());
        textbook.type("fresh.conf");
        textbook.key(Qt::Key_Return);
        QTRY_VERIFY(textbook.item("unsaved")->property("opened").toBool());

        textbook.key(Qt::Key_Escape);
        QTRY_VERIFY(!textbook.item("unsaved")->property("opened").toBool());
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
    }

    // At its narrowest, the window still has room for every label and button:
    // none is squeezed away or runs past what it's in.
    void everythingFitsTheNarrowestWindow()
    {
        TextbookWindow textbook;
        QVERIFY(textbook.load("root/a.conf", "root"));
        auto *editor = qobject_cast<QQuickItem *>(textbook.item("editorView"));
        auto *sidebar = qobject_cast<QQuickItem *>(textbook.item("sidebar"));
        textbook.window->resize(textbook.window->minimumSize());
        QTRY_COMPARE(textbook.window->contentItem()->width(), textbook.window->minimumWidth());
        QTRY_VERIFY(editor->width() >= 200);
        QVERIFY(sidebar->width() >= 140);

        // Every shown text under an item that isn't inside it, or has so
        // little room that it's wrapped to more than two lines.
        auto misfits = [](QQuickItem *in) {
            QStringList out;
            QList<QQuickItem *> queue{in};
            while (!queue.isEmpty()) {
                QQuickItem *item = queue.takeFirst();
                if (!item->isVisible())
                    continue;
                queue << item->childItems();
                const QString text = item->property("text").toString();
                const QRectF at = item->mapRectToItem(in, QRectF(0, 0, item->width(), item->height()));
                if (!text.isEmpty() && (at.left() < 0 || at.right() > in->width() + .5 || at.width() < 1
                                        || item->property("lineCount").toInt() > 2))
                    out << QString("%1 at %2-%3 of %4").arg(text).arg(at.left()).arg(at.right()).arg(in->width());
            }
            return out.join(", ");
        };
        textbook.key(Qt::Key_Tab, Qt::ControlModifier);
        textbook.key(Qt::Key_H, Qt::ControlModifier);
        auto *findBar = qobject_cast<QQuickItem *>(textbook.item("findBar"));
        auto *field = qobject_cast<QQuickItem *>(textbook.item("findField"));
        QTRY_VERIFY(findBar->isVisible() && findBar->height() > 0);
        textbook.type("a");
        QTRY_COMPARE(misfits(findBar), QString());
        QVERIFY(field->width() >= 140);

        textbook.key(Qt::Key_Escape);
        textbook.key(Qt::Key_F1);
        auto *help = qobject_cast<QQuickItem *>(textbook.item("help"));
        QTRY_VERIFY(help->isVisible());
        QTRY_COMPARE(misfits(help), QString());
        textbook.key(Qt::Key_Escape);

        // The dialog with the most buttons, which keep their distance from
        // its edge.
        textbook.type("x");
        textbook.key(Qt::Key_W, Qt::ControlModifier);
        QObject *dialog = textbook.item("unsaved");
        QTRY_VERIFY(dialog->property("opened").toBool());
        auto *content = dialog->property("contentItem").value<QQuickItem *>();
        QTRY_COMPARE(misfits(content), QString());
    }

    void theFindBarCountsWhatItFinds()
    {
        TextbookWindow textbook;
        write(textbook.path("root/r.conf"), "foo one foo\n");
        QVERIFY(textbook.load("root/r.conf", ""));
        textbook.key(Qt::Key_F, Qt::ControlModifier);
        QObject *field = textbook.item("findField");
        QCOMPARE(field->property("hint").toString(), QString());
        textbook.type("foo");
        QCOMPARE(field->property("hint").toString(), QString("2 matches"));
        textbook.type(" ");
        QCOMPARE(field->property("hint").toString(), QString("1 match"));
        textbook.type("x");
        QCOMPARE(field->property("hint").toString(), QString("No matches"));

        textbook.key(Qt::Key_Backspace);
        textbook.key(Qt::Key_Backspace);
        textbook.key(Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(field->property("hint").toString(), QString("2 matches"));
        textbook.key(Qt::Key_H, Qt::ControlModifier);
        textbook.key(Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(field->property("hint").toString(), QString("Replaced 2"));
    }

    void findBarClearsReplacedHintOnReopenAndFileChange()
    {
        TextbookWindow textbook;
        write(textbook.path("root/r.conf"), "foo one foo\n");
        QVERIFY(textbook.load("root/r.conf", ""));
        QObject *bar = textbook.item("findBar");

        textbook.key(Qt::Key_H, Qt::ControlModifier);
        QVERIFY(bar->property("visible").toBool());
        textbook.type("foo");
        textbook.key(Qt::Key_Tab);
        textbook.type("bar");
        textbook.key(Qt::Key_Return, Qt::ControlModifier);
        QVERIFY(!bar->property("replaced").toString().isEmpty());

        // Reopening the bar clears the previous Replace All count.
        textbook.key(Qt::Key_Escape);
        textbook.key(Qt::Key_F, Qt::ControlModifier);
        QCOMPARE(bar->property("replaced").toString(), QString());

        // Opening another file clears it too.
        bar->setProperty("replaced", "Replaced 1");
        textbook.doc.open(textbook.path("root/a.conf"));
        QCOMPARE(bar->property("replaced").toString(), QString());
    }

    void ctrlShiftTabDoesNotOutdent()
    {
        TextbookWindow textbook;
        write(textbook.path("root/i.conf"), "    a = 1\n");
        QVERIFY(textbook.load("root/i.conf", ""));
        QTRY_VERIFY(textbook.editorFocused());

        textbook.key(Qt::Key_Backtab, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(textbook.doc.textDocument()->toPlainText(), QString("    a = 1\n"));
        textbook.key(Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(textbook.doc.textDocument()->toPlainText(), QString("a = 1\n"));
    }

    void sidebarEmptyKeysKeepNoSelection()
    {
        TextbookWindow textbook;
        QDir(textbook.path("")).mkpath("empty");
        QVERIFY(textbook.load("", "empty"));
        QTRY_VERIFY(textbook.sidebar()->property("treeFocused").toBool());
        QObject *list = textbook.item("fileList");
        QCOMPARE(list->property("currentIndex").toInt(), -1);

        textbook.key(Qt::Key_Home);
        textbook.key(Qt::Key_End);
        textbook.key(Qt::Key_PageDown);
        textbook.key(Qt::Key_PageUp);
        QCOMPARE(list->property("currentIndex").toInt(), -1);
    }

    void closesToAnEmptyDocument()
    {
        QTemporaryDir dir;
        write(dir.filePath("x.lua"), "-- x\n");
        QTextDocument text;
        Document doc;
        doc.attachDocument(&text);
        QVERIFY(doc.open(dir.filePath("x.lua")));
        append(&text, "more\n");
        QVERIFY(doc.modified());

        QSignalSpy changed(&doc, &Document::fileChanged);
        doc.close();
        QCOMPARE(changed.count(), 1);
        QVERIFY(doc.path().isEmpty());
        QVERIFY(text.toPlainText().isEmpty());
        QVERIFY(!doc.modified());
        QVERIFY(doc.editable());
        QCOMPARE(doc.problem(), QString("None"));
    }

    // Languages and highlighting.

    void picksLanguages()
    {
        QCOMPARE(Highlighter::languageFor("/h/.config/nvim/init.lua", ""), QString("lua"));
        QCOMPARE(Highlighter::languageFor("/h/.config/kitty/kitty.conf", ""), QString("conf"));
        QCOMPARE(Highlighter::languageFor("/h/.config/waybar/config.jsonc", ""), QString("jsonc"));
        QCOMPARE(Highlighter::languageFor("/h/.config/waybar/style.css", ""), QString("css"));
        QCOMPARE(Highlighter::languageFor("/h/.bashrc", ""), QString("shell"));
        QCOMPARE(Highlighter::languageFor("/h/PKGBUILD", ""), QString("shell"));
        QCOMPARE(Highlighter::languageFor("/h/bin/thing", "#!/bin/bash"), QString("shell"));
        QCOMPARE(Highlighter::languageFor("/h/notes", "hello"), QString("text"));
        QCOMPARE(Highlighter::commentPrefix("jsonc"), QString("//"));
        QCOMPARE(Highlighter::commentPrefix("text"), QString());
    }

    void highlightsLua()
    {
        QCOMPARE(Highlighter::tokens("lua", {"local x = \"a -- b\" -- c"}),
                 QString("wwwww.k...ssssssss.cccc"));
        // A long comment holding ]] ends only at its own level.
        QCOMPARE(Highlighter::tokens("lua", {"--[==[ a ]] b", "]==] x = 1"}),
                 QString("ccccccccccccc\ncccc.k...n"));
        QCOMPARE(Highlighter::tokens("lua", {"s = 'it\\'s' == nil"}),
                 QString("k...sssssss....xxx"));
        QCOMPARE(Highlighter::tokens("conf", {"; ini comment", "key = a;b"}),
                 QString("ccccccccccccc\nkkk......"));
    }

    void highlightsShell()
    {
        QCOMPARE(Highlighter::tokens("shell", {"echo ${#arr} # note"}),
                 QString(".....xxxxxxx.cccccc"));
        QCOMPARE(Highlighter::tokens("shell", {"export EDITOR='a#b'"}),
                 QString("wwwwww.kkkkkk.sssss"));
    }

    void leavesVeryLongLinesUncolored()
    {
        // A document reports its changes only once it has a layout, which the
        // TextEdit's always does.
        QTextDocument document;
        document.documentLayout();
        Highlighter highlighter(&document, nullptr);
        highlighter.setLanguage("jsonc");
        const QString longLine = "\"k\": " + QString(Highlighter::LongLine, '1');
        document.setPlainText(longLine + "\n\"k\": 1");
        QVERIFY(document.firstBlock().layout()->formats().isEmpty());
        QVERIFY(!document.lastBlock().layout()->formats().isEmpty());

        // A long line that closes a block comment still closes it.
        highlighter.setLanguage("css");
        document.setPlainText("/* open\n" + QString(Highlighter::LongLine, 'x') + " */\na: 1;");
        const auto formats = document.lastBlock().layout()->formats();
        QVERIFY(!formats.isEmpty());
        QVERIFY(!formats.first().format.fontItalic()); // a key, not a comment
    }

    void highlightsDataFormats()
    {
        QCOMPARE(Highlighter::tokens("jsonc", {"{\"a\": \"b\", // c"}),
                 QString(".kkk..sss..cccc"));
        QCOMPARE(Highlighter::tokens("toml", {"[server]", "msg = \"\"\"", "# not a comment", "\"\"\""}),
                 QString("wwwwwwww\nkkk...sss\nsssssssssssssss\nsss"));
        QCOMPARE(Highlighter::tokens("yaml", {"- name: x#y # z", "  on: true"}),
                 QString("..kkkk......ccc\n..xx..xxxx"));
        QCOMPARE(Highlighter::tokens("conf", {"general {", "    gaps_in = 5 # px", "}"}),
                 QString("wwwwwww..\n....kkkkkkk...n.cccc\n."));
        QCOMPARE(Highlighter::tokens("css", {"@define-color fg #ffcead; /* c */"}),
                 QString("wwwwwwwwwwwww....nnnnnnn..ccccccc"));
        // Non-ASCII after # isn't a hex digit, and high-level Lua comments
        // don't collide with Lua long strings.
        QCOMPARE(Highlighter::tokens("css", {QStringLiteral("#é #abc")}),
                 QString("...nnnn"));
        const QString eq(100, '=');
        const QString open = "--[" + eq + "[";
        const QString close = "]" + eq + "]";
        QCOMPARE(Highlighter::tokens("lua", {open, "still comment", close}),
                 QString(open.size(), 'c') + "\n" + QString(13, 'c') + "\n" + QString(close.size(), 'c'));
    }

    // Edits, through a real TextEdit and its own undo stack.

    void editsAreSingleUndoSteps()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nTextEdit { textFormat: TextEdit.PlainText }", {});
        std::unique_ptr<QQuickItem> edit(qobject_cast<QQuickItem *>(component.create()));
        QVERIFY(edit);

        QTemporaryDir dir;
        const QString path = dir.filePath("t.lua");
        write(path, "a = 1\n    b = 2\n");
        Document doc;
        doc.attach(edit.get());
        Editing editing(&doc);
        QVERIFY(doc.open(path));
        auto text = [&] { return edit->property("text").toString(); };
        auto undo = [&] { QMetaObject::invokeMethod(edit.get(), "undo"); };
        auto redo = [&] { QMetaObject::invokeMethod(edit.get(), "redo"); };
        QVERIFY(!edit->property("canUndo").toBool());

        editing.toggleComment(0, 12);
        // Lined up at the shallowest indentation of the lines, as VSCode does.
        QCOMPARE(text(), QString("-- a = 1\n--     b = 2\n"));
        undo();
        QCOMPARE(text(), QString("a = 1\n    b = 2\n"));
        QVERIFY(!doc.modified());
        redo();
        QCOMPARE(text(), QString("-- a = 1\n--     b = 2\n"));
        editing.toggleComment(0, 20);
        QCOMPARE(text(), QString("a = 1\n    b = 2\n"));

        editing.indent(0, 10);
        QCOMPARE(text(), QString("    a = 1\n        b = 2\n"));
        editing.outdent(0, 20);
        editing.outdent(0, 20);
        QCOMPARE(text(), QString("a = 1\nb = 2\n"));
        undo();
        QCOMPARE(text(), QString("a = 1\n    b = 2\n"));

        // In CSS, a line that only opens with an inline comment isn't
        // commented: it's wrapped whole, and unwrapped back.
        {
            const QString css = dir.filePath("t.css");
            write(css, "/* bar */ .bar { color: red; }\n");
            QVERIFY(doc.open(css));
            editing.toggleComment(0, 0);
            // The */ inside is escaped, so the whole line is one comment.
            QCOMPARE(text(), QString("/* /* bar *\\/ .bar { color: red; } */\n"));
            const QString commented = text().trimmed();
            QCOMPARE(Highlighter::tokens("css", {commented}), QString(commented.size(), 'c'));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString("/* bar */ .bar { color: red; }\n"));
            // A *\/ that was already there comes back as it was.
            write(css, ".x::after { content: \"*\\/ and */\"; }\n");
            QVERIFY(doc.open(css));
            editing.toggleComment(0, 0);
            QCOMPARE(Highlighter::tokens("css", {text().trimmed()}), QString(text().trimmed().size(), 'c'));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString(".x::after { content: \"*\\/ and */\"; }\n"));
            // Trailing spaces, empty comments, /*/ and two inline comments.
            write(css, "/* color: red; */  \n");
            QVERIFY(doc.open(css));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString("color: red;  \n"));

            write(css, "/* */\ncolor: red;\n");
            QVERIFY(doc.open(css));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString("\ncolor: red;\n"));

            write(css, "/**/\ncolor: red;\n");
            QVERIFY(doc.open(css));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString("\ncolor: red;\n"));

            write(css, "/*/\n");
            QVERIFY(doc.open(css));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString("/* /*\\/ */\n"));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString("/*/\n"));

            write(css, "/* a */ .x { } /* b */\n");
            QVERIFY(doc.open(css));
            editing.toggleComment(0, 0);
            QCOMPARE(Highlighter::tokens("css", {text().trimmed()}), QString(text().trimmed().size(), 'c'));
            editing.toggleComment(0, 0);
            QCOMPARE(text(), QString("/* a */ .x { } /* b */\n"));
            QVERIFY(doc.open(path));
        }

        // Enter keeps the indentation.
        const int end = text().indexOf("2") + 1;
        QCOMPARE(editing.newline(end, end), end + 5);
        QCOMPARE(text(), QString("a = 1\n    b = 2\n    \n"));
        undo();

        QCOMPARE(editing.matchCount("= ", false), 2);
        QCOMPARE(editing.replaceAll("= ", ":= ", true), 2);
        QCOMPARE(text(), QString("a := 1\n    b := 2\n"));
        undo();
        QCOMPARE(text(), QString("a = 1\n    b = 2\n"));
        QCOMPARE(editing.find("=", 3, false, false), QVariantList({12, 13}));
        QCOMPARE(editing.find("=", 13, false, false), QVariantList({2, 3})); // wraps around
        QCOMPARE(editing.lineOf(7), 2);
        QCOMPARE(editing.positionOfLine(2), 6);
    }

    void matchCountMatchesQTextDocumentFind()
    {
        QTextDocument text;
        text.setPlainText(QStringLiteral("aaa\nFoo foo\na\u00A0b\nend"));
        Document doc;
        doc.attachDocument(&text);
        Editing editing(&doc);

        auto verify = [&](const QString &needle, bool caseSensitive) {
            int expected = 0;
            QTextCursor cursor(&text);
            const auto flags = caseSensitive ? QTextDocument::FindCaseSensitively : QTextDocument::FindFlags();
            while (!(cursor = text.find(needle, cursor, flags)).isNull())
                ++expected;
            QCOMPARE(editing.matchCount(needle, caseSensitive), expected);
        };
        verify("aa", false);
        verify("foo", false);
        verify("foo", true);
        verify("a b", false);
        verify(QStringLiteral("a\u00A0b"), false);
        verify("foo\na", false);
        verify("", false);
    }

    // QML calls these from Ctrl+O and Ctrl+S; textbook C++ methods it can't.
    // A portal that owns its name but never answers can't freeze Textbook:
    // asking it, and asking again, return at once.
    void aHungPortalDoesntFreeze()
    {
        if (QStandardPaths::findExecutable("dbus-daemon").isEmpty())
            QSKIP("needs dbus-daemon for a private bus");
        QProcess daemon;
        daemon.start("dbus-daemon", {"--session", "--print-address", "--nofork"});
        QVERIFY(daemon.waitForReadyRead(5000));
        const QString address = QString::fromUtf8(daemon.readLine()).trimmed();
        QDBusConnection bus = QDBusConnection::connectToBus(address, "textbook-test");
        QVERIFY(bus.isConnected());

        // A copy of this test program takes the portal's name, then is
        // stopped outright, so nothing on its side answers anything.
        QProcess portal;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("TEXTBOOK_HUNG_PORTAL_BUS", address);
        portal.setProcessEnvironment(environment);
        portal.start(QCoreApplication::applicationFilePath(), {"hungPortal"});
        QTRY_VERIFY_WITH_TIMEOUT(bus.interface()->isServiceRegistered("org.freedesktop.portal.Desktop"), 10000);
        ::kill(portal.processId(), SIGSTOP);

        PortalFilePicker picker(nullptr, bus);
        QElapsedTimer clock;
        clock.start();
        picker.openFile(QDir::tempPath());
        QVERIFY2(clock.elapsed() < 1000, qPrintable(QString::number(clock.elapsed())));
        // Asking again replaces the stuck request, promptly too.
        clock.restart();
        picker.saveFile(QDir::tempPath() + "/x.conf");
        QVERIFY2(clock.elapsed() < 1000, qPrintable(QString::number(clock.elapsed())));

        portal.kill();
        portal.waitForFinished();
        QDBusConnection::disconnectFromBus("textbook-test");
        daemon.kill();
        daemon.waitForFinished();
    }

    // The portal aHungPortalDoesntFreeze stops: run only as its helper.
    void hungPortal()
    {
        const QString address = qEnvironmentVariable("TEXTBOOK_HUNG_PORTAL_BUS");
        if (address.isEmpty())
            QSKIP("the hung portal's helper, run by aHungPortalDoesntFreeze");
        QDBusConnection portal = QDBusConnection::connectToBus(address, "hung-portal");
        QVERIFY(portal.registerService("org.freedesktop.portal.Desktop"));
        QThread::sleep(60);
    }

    void filePickerIsCallableFromQml()
    {
        QVERIFY(PortalFilePicker::staticMetaObject.indexOfMethod("openFile(QString)") >= 0);
        QVERIFY(PortalFilePicker::staticMetaObject.indexOfMethod("saveFile(QString)") >= 0);
    }

    void portalFilePickerDefaultsToHomeAndClosesOnDestroy()
    {
        if (QStandardPaths::findExecutable("dbus-daemon").isEmpty())
            QSKIP("needs dbus-daemon for a private bus");
        QProcess daemon;
        daemon.start("dbus-daemon", {"--session", "--print-address", "--nofork"});
        QVERIFY(daemon.waitForReadyRead(5000));
        const QString address = QString::fromUtf8(daemon.readLine()).trimmed();
        QDBusConnection serviceBus = QDBusConnection::connectToBus(address, "portal-service");
        QDBusConnection clientBus = QDBusConnection::connectToBus(address, "portal-client");
        QVERIFY(serviceBus.isConnected() && clientBus.isConnected());
        QVERIFY(serviceBus.registerService("org.freedesktop.portal.Desktop"));

        FakePortalRequest request;
        FakePortalChooser chooser(serviceBus, clientBus.baseService(), &request);
        QVERIFY(serviceBus.registerObject("/org/freedesktop/portal/desktop", &chooser, QDBusConnection::ExportAllSlots));

        const QByteArray expectedHome = QDir::homePath().toUtf8() + '\0';
        {
            PortalFilePicker picker(nullptr, clientBus);
            // Empty folder falls back to $HOME rather than sending "\0".
            picker.openFile("");
            QTRY_VERIFY(!chooser.lastOptions.isEmpty());
            QCOMPARE(chooser.lastOptions.value("current_folder").toByteArray(), expectedHome);

            // Missing folder in saveFile also falls back to $HOME.
            chooser.lastOptions.clear();
            QTemporaryDir dir;
            picker.saveFile(dir.filePath("missing/new.conf"));
            QTRY_VERIFY(!chooser.lastOptions.isEmpty());
            QCOMPARE(chooser.lastOptions.value("current_folder").toByteArray(), expectedHome);
            request.closed = false;
        }
        // Destroying the picker closes any still-pending portal request.
        QTRY_VERIFY(request.closed);

        QDBusConnection::disconnectFromBus("portal-client");
        QDBusConnection::disconnectFromBus("portal-service");
        daemon.kill();
        daemon.waitForFinished();
    }

    // The theme.

    void themeReadsTheUsersFileFromTheConfigFolder()
    {
        const QByteArray config = qgetenv("XDG_CONFIG_HOME"), data = qgetenv("XDG_DATA_HOME");
        qputenv("XDG_CONFIG_HOME", "/c");
        qputenv("XDG_DATA_HOME", "/d");
        QCOMPARE(Theme::userThemes(), QString("/c/dwm-titus/themes.toml"));
        QCOMPARE(Theme::managedThemes(), QString("/d/dwm-titus/config/themes.toml"));
        // Relative ones don't count, by the XDG specification.
        qputenv("XDG_CONFIG_HOME", "c");
        qunsetenv("XDG_DATA_HOME");
        QCOMPARE(Theme::userThemes(), QDir::homePath() + "/.config/dwm-titus/themes.toml");
        QCOMPARE(Theme::managedThemes(), QDir::homePath() + "/.local/share/dwm-titus/config/themes.toml");
        TextbookWindow::restore("XDG_CONFIG_HOME", config);
        TextbookWindow::restore("XDG_DATA_HOME", data);
    }

    void themeWithoutFilesIsNord()
    {
        QTemporaryDir dir;
        Theme theme(dir.filePath("themes.toml"), dir.filePath("managed.toml"));
        QCOMPARE(theme.background(), QColor("#2E3440"));
        QCOMPARE(theme.surface(), QColor("#434C5E"));
        QCOMPARE(theme.accent(), QColor("#81A1C1"));
        QVERIFY(!theme.light());
    }

    // Each color comes from the key the panel takes it from, or the one that
    // stands in for it. These are far enough apart to be left as they are.
    void themeFollowsThePanelsRoles()
    {
        QTemporaryDir dir;
        write(dir.filePath("themes.toml"),
              "[active]\ntheme = \"mine\" # not other\n\n[theme.other]\nterm_bg = \"#FFFFFF\"\n\n"
              "[theme.mine] # the one\nterm_bg = \"#000000\"\nterm_bg = \"#FFFFFF\"\nnormbgcolor=\"#101010\"\n"
              "normfgcolor = \"#F0F0F0\"  # text\nselfgcolor = \"#FFFFFF\"\nselbordercolor = \"#00FFFF\"\n"
              "term_color1 = \"#FF9999\"\nterm_color2 = \"#99FF99\"\nterm_color3 = \"#FFFF99\"\n"
              "term_color4 = \"#9999FF\"\nterm_color5 = \"#FF99FF\"\nterm_color6 = \"oops\"\n");
        Theme theme(dir.filePath("themes.toml"), dir.filePath("managed.toml"));
        QCOMPARE(theme.background(), QColor("#000000"));
        QCOMPARE(theme.surface(), QColor("#101010"));
        QCOMPARE(theme.foreground(), QColor("#F0F0F0"));
        QCOMPARE(theme.brightForeground(), QColor("#FFFFFF"));
        QCOMPARE(theme.accent(), QColor("#00FFFF"));
        QCOMPARE(theme.accentText(), QColor("#00FFFF"));
        QCOMPARE(theme.accentForeground(), QColor("#000000"));
        QCOMPARE(theme.red(), QColor("#FF9999"));
        QCOMPARE(theme.green(), QColor("#99FF99"));
        QCOMPARE(theme.yellow(), QColor("#FFFF99"));
        QCOMPARE(theme.blue(), QColor("#9999FF"));
        QCOMPARE(theme.magenta(), QColor("#FF99FF"));
        // Not a color, so the accent stands in.
        QCOMPARE(theme.cyan(), QColor("#00FFFF"));
        QVERIFY(!theme.light());
    }

    // The palette from before themes had names, and a name no theme has.
    void themeReadsTheUnnamedPalette()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath("themes.toml");
        write(file, "[colors]\nnormbgcolor = \"#101010\"\nselbordercolor = \"#00FFFF\"\n");
        auto palette = Theme::readPalette(file);
        QVERIFY(palette);
        QCOMPARE(palette->colors.value("normbgcolor"), QColor("#101010"));
        Theme theme(file, dir.filePath("managed.toml"));
        QCOMPARE(theme.background(), QColor("#101010"));

        write(file, "[active]\ntheme = \"gone\"\n[theme.nord]\nterm_bg = \"#101010\"\n");
        palette = Theme::readPalette(file);
        QVERIFY(palette);
        QVERIFY(palette->colors.isEmpty());

        write(file, "# nothing set\n");
        QVERIFY(!Theme::readPalette(file));
        QVERIFY(!Theme::readPalette(dir.path()));
        QVERIFY(!Theme::readPalette(dir.filePath("missing.toml")));
        // A pipe would keep the window from ever opening.
        QCOMPARE(::mkfifo(QFile::encodeName(dir.filePath("pipe")).constData(), 0600), 0);
        QVERIFY(!Theme::readPalette(dir.filePath("pipe")));
    }

    void themeFollowsTheFileLive()
    {
        QTemporaryDir dir;
        const QString user = dir.filePath("config/dwm-titus/themes.toml"), managed = dir.filePath("data/themes.toml");
        QDir(dir.path()).mkpath("data");
        write(managed, onlyBackground("#000001"));
        Theme theme(user, managed);
        QSignalSpy changed(&theme, &Theme::changed);
        QCOMPARE(theme.background(), QColor("#000001"));

        // The managed copy counts while the user has none, and theirs takes
        // over once it's there, along with the folders it's in.
        replace(managed, onlyBackground("#000002"));
        QTRY_COMPARE(theme.background(), QColor("#000002"));
        QDir(dir.path()).mkpath("config/dwm-titus");
        write(user, onlyBackground("#000003"));
        QTRY_COMPARE(theme.background(), QColor("#000003"));

        // Written in place, and replaced, more than once.
        write(user, onlyBackground("#000004"));
        QTRY_COMPARE(theme.background(), QColor("#000004"));
        replace(user, onlyBackground("#000005"));
        QTRY_COMPARE(theme.background(), QColor("#000005"));
        replace(user, onlyBackground("#FFFFF6") + "dark_mode = false\n");
        QTRY_COMPARE(theme.background(), QColor("#FFFFF6"));
        QVERIFY(theme.light());

        // A change that isn't to the colors announces nothing.
        QTest::qWait(200);
        changed.clear();
        replace(user, onlyBackground("#FFFFF6") + "dark_mode = false\ngtk_theme = \"Nordic\"\n");
        QTest::qWait(300);
        QCOMPARE(changed.count(), 0);

        QVERIFY(QFile::remove(user));
        QTRY_COMPARE(theme.background(), QColor("#000002"));
        QVERIFY(!theme.light());
    }

    // Other files coming and going beside the theme's folder don't put its
    // change off.
    void themeChangesInABusyFolder()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("dwm-titus");
        const QString file = dir.filePath("dwm-titus/themes.toml");
        write(file, onlyBackground("#000001"));
        Theme theme(file, dir.filePath("managed.toml"));
        int written = 0;
        QTimer busy;
        connect(&busy, &QTimer::timeout, this, [&] { write(dir.filePath(QString("other%1").arg(++written)), "x"); });
        busy.start(20);
        replace(file, onlyBackground("#000002"));
        QTRY_COMPARE_WITH_TIMEOUT(theme.background(), QColor("#000002"), 2000);
        QVERIFY(written > 0);
    }

    // A themes.toml linked from a dotfiles folder, changed there.
    void themeFollowsALinkedFile()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("dotfiles");
        QDir(dir.path()).mkpath("config");
        const QString file = dir.filePath("dotfiles/themes.toml"), link = dir.filePath("config/themes.toml");
        write(file, onlyBackground("#000001"));
        QVERIFY(QFile::link(file, link));
        Theme theme(link, dir.filePath("managed.toml"));
        QCOMPARE(theme.background(), QColor("#000001"));
        for (const char *color : {"#000002", "#000003"}) {
            replace(file, onlyBackground(color));
            QTRY_COMPARE(theme.background(), QColor(color));
        }
    }

    // A theme change recolors the open file's code, not only the window.
    void aThemeChangeRecolorsTheCode()
    {
        TextbookWindow textbook;
        write(textbook.path("root/a.conf"), "# note\n");
        QVERIFY(textbook.load("root/a.conf", ""));
        auto comment = [&] {
            return textbook.doc.textDocument()->firstBlock().layout()->formats().first().format.foreground().color();
        };
        for (const char *name : {"dracula", "rosepine-dawn"}) {
            const QColor background = themeKeys(name).value("term_bg");
            replace(textbook.path("themes.toml"), withActive(name));
            QTRY_COMPARE(textbook.window->color(), background);
            QCOMPARE(comment(), textbook.theme.secondaryForeground());
        }
    }

    void everyThemeIsReadable_data()
    {
        QTest::addColumn<bool>("light");
        const QStringList dark{"nord", "dracula", "gruvbox", "catppuccin", "tokyonight", "onedark", "solarized",
                               "rosepine", "everforest", "monochrome"};
        const QStringList light{"catppuccin-latte", "gruvbox-light", "solarized-light", "rosepine-dawn", "tokyonight-day"};
        for (const QString &name : dark)
            QTest::newRow(qPrintable(name)) << false;
        for (const QString &name : light)
            QTest::newRow(qPrintable(name)) << true;
    }

    // In every theme dwm-titus ships, each text color has the 4.5:1 contrast
    // WCAG asks for on everything the window draws it on, and the kinds of
    // code stay apart from each other and from plain text.
    void everyThemeIsReadable()
    {
        QFETCH(bool, light);
        const QString name = QTest::currentDataTag();
        QTemporaryDir dir;
        write(dir.filePath("themes.toml"), withActive(name.toLatin1()));
        const Theme theme(dir.filePath("themes.toml"), dir.filePath("managed.toml"));
        const auto keys = themeKeys(name.toLatin1());
        QCOMPARE(theme.light(), light);
        QCOMPARE(theme.background(), keys.value("term_bg"));
        QCOMPARE(theme.surface(), keys.value("normbgcolor"));
        QCOMPARE(theme.accent(), keys.value("selbordercolor"));

        const QColor background = theme.background(), surface = theme.surface(), accent = theme.accent();
        const QColor text = theme.foreground(), line = tinted(background, text, .05);
        const QMap<QString, QPair<QColor, QList<QColor>>> drawn{
            {"text", {text, {background, line, surface, tinted(surface, text, .04), tinted(surface, text, .08),
                             tinted(surface, text, .14), tinted(background, text, .12),
                             tinted(background, theme.red(), .14), tinted(background, accent, .14)}}},
            {"bright text", {theme.brightForeground(), {background, surface, tinted(background, accent, .35),
                                                        tinted(background, accent, .22), tinted(surface, accent, .22),
                                                        tinted(surface, accent, .25), tinted(surface, accent, .3)}}},
            {"quiet text", {theme.secondaryForeground(), {background, line}}},
            {"quiet text beside", {theme.surfaceSecondaryForeground(), {surface, tinted(surface, text, .08)}}},
            {"text on the accent", {theme.accentForeground(), {accent, theme.accentHovered(), theme.accentPressed()}}},
            {"text in the accent", {theme.accentText(), {background}}},
            {"red", {theme.red(), {background}}},
            {"green", {theme.green(), {background, line}}},
            {"yellow", {theme.yellow(), {background, line}}},
            {"blue", {theme.blue(), {background, line}}},
            {"magenta", {theme.magenta(), {background, line}}},
            {"cyan", {theme.cyan(), {background, line}}},
        };
        QStringList faint;
        for (auto it = drawn.begin(); it != drawn.end(); ++it)
            for (const QColor &under : it->second)
                if (const double ratio = contrast(it->first, under); ratio < 4.5)
                    faint << QString("%1 %2 on %3: %4").arg(it.key(), it->first.name(), under.name()).arg(ratio);
        QVERIFY2(faint.isEmpty(), qPrintable(faint.join('\n')));

        const QList<QColor> code{text, theme.secondaryForeground(), theme.green(), theme.yellow(), theme.blue(),
                                 theme.magenta(), theme.cyan()};
        for (int a = 0; a < code.size(); ++a)
            for (int b = a + 1; b < code.size(); ++b)
                QVERIFY2(code[a] != code[b], qPrintable(code[a].name()));
    }

private:
    // A themes.toml whose active theme sets a background and nothing else.
    static QByteArray onlyBackground(const QByteArray &color)
    {
        return "[active]\ntheme = \"mine\"\n[theme.mine]\nterm_bg = \"" + color + "\"\n";
    }

    // dwm-titus's own themes with one of them active, and that one's colors.
    static QByteArray withActive(const QByteArray &name)
    {
        return "[active]\ntheme = \"" + name + "\"\n" + read(QFINDTESTDATA("themes.toml"));
    }
    static QHash<QString, QColor> themeKeys(const QByteArray &name)
    {
        QTemporaryDir dir;
        write(dir.filePath("themes.toml"), withActive(name));
        return Theme::readPalette(dir.filePath("themes.toml"))->colors;
    }

    // What a color drawn at an opacity over another comes out as.
    static QColor tinted(const QColor &under, const QColor &over, double opacity)
    {
        auto channel = [&](double below, double above) { return below + (above - below) * opacity; };
        return QColor::fromRgbF(channel(under.redF(), over.redF()), channel(under.greenF(), over.greenF()),
                                channel(under.blueF(), over.blueF()));
    }

    // The WCAG contrast ratio.
    static double contrast(const QColor &a, const QColor &b)
    {
        auto luminance = [](const QColor &c) {
            auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
            return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
        };
        const double x = luminance(a), y = luminance(b);
        return (std::max(x, y) + .05) / (std::min(x, y) + .05);
    }

    static void write(const QString &path, const QByteArray &contents)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(contents);
    }

    // Replaces the file the way other editors do, so the watch has to re-arm.
    static void replace(const QString &path, const QByteArray &contents)
    {
        write(path + ".tmp", contents);
        QVERIFY(::rename(QFile::encodeName(path + ".tmp").constData(), QFile::encodeName(path).constData()) == 0);
    }

    // Main.qml as main.cpp loads it, over a folder with a.conf and b.conf
    // in root/, with settings and the trash kept in the temporary folder.
    struct TextbookWindow {
        QTemporaryDir dir;
        QByteArray config = qgetenv("XDG_CONFIG_HOME"), data = qgetenv("XDG_DATA_HOME");
        Theme theme{dir.filePath("themes.toml"), dir.filePath("managed.toml")};
        Document doc;
        Editing editing{&doc};
        PortalFilePicker picker;
        FileTree files;
        Launcher launcher;
        QQmlApplicationEngine engine;
        QQuickWindow *window = nullptr;
        int startLine = 0;

        TextbookWindow()
        {
            QDir(dir.path()).mkpath("root");
            QDir(dir.path()).mkpath("data");
            write(path("root/a.conf"), "a\n");
            write(path("root/b.conf"), "b\n");
            qputenv("XDG_CONFIG_HOME", QFile::encodeName(path("config")));
            qputenv("XDG_DATA_HOME", QFile::encodeName(path("data")));
            doc.setTheme(&theme);
        }
        ~TextbookWindow()
        {
            delete window;
            restore("XDG_CONFIG_HOME", config);
            restore("XDG_DATA_HOME", data);
        }
        static void restore(const char *name, const QByteArray &value)
        {
            if (value.isNull())
                qunsetenv(name);
            else
                qputenv(name, value);
        }

        QString path(const QString &relative) const { return QDir::cleanPath(dir.filePath(relative)); }

        bool load(const QString &file, const QString &folder)
        {
            QQmlContext *context = engine.rootContext();
            context->setContextProperty("theme", &theme);
            context->setContextProperty("doc", &doc);
            context->setContextProperty("editing", &editing);
            context->setContextProperty("picker", &picker);
            context->setContextProperty("files", &files);
            context->setContextProperty("launcher", &launcher);
            context->setContextProperty("startPath", file.isEmpty() ? QString() : path(file));
            context->setContextProperty("startLine", startLine);
            context->setContextProperty("startFolder", folder.isEmpty() ? QString() : path(folder));
            context->setContextProperty("homePath", QDir::homePath());
            engine.load(QUrl::fromLocalFile(sourceFolder() + "/Main.qml"));
            if (engine.rootObjects().isEmpty())
                return false;
            window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            window->requestActivate();
            return window && QTest::qWaitForWindowActive(window);
        }

        // By objectName, through both the object and the item trees: an
        // ApplicationWindow's items aren't all its QObject children.
        QObject *item(const char *name) const
        {
            QList<QObject *> queue{window};
            QSet<QObject *> seen;
            while (!queue.isEmpty()) {
                QObject *object = queue.takeFirst();
                if (!object || seen.contains(object))
                    continue;
                seen.insert(object);
                if (object->objectName() == QLatin1String(name))
                    return object;
                queue << object->children();
                if (auto *quick = qobject_cast<QQuickItem *>(object))
                    for (QQuickItem *child : quick->childItems())
                        queue << child;
                if (object == window)
                    queue << window->contentItem();
            }
            qWarning("no %s in the window", name);
            return nullptr;
        }
        QObject *sidebar() const { return item("sidebar"); }
        bool editorFocused() const
        {
            QQuickItem *focus = window->activeFocusItem();
            auto *editor = qobject_cast<QQuickItem *>(item("editorView"));
            return focus && editor && editor->isAncestorOf(focus);
        }
        void key(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) { QTest::keyClick(window, key, modifiers); }
        void type(const char *text)
        {
            for (const char *c = text; *c; ++c)
                QTest::keyClick(window, *c);
        }
    };

    static QStringList names(const FileTree &tree)
    {
        QStringList names;
        for (int i = 0; i < tree.rowCount(); ++i)
            names << tree.data(tree.index(i), FileTree::NameRole).toString();
        return names;
    }

    static QByteArray read(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<unreadable>");
    }

    static void undo(QQuickItem *edit)
    {
        edit->property("textDocument").value<QQuickTextDocument *>()->textDocument()->undo();
    }

    static void append(QTextDocument *document, const QString &text)
    {
        QTextCursor cursor(document);
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(text);
    }

    static int mode(const QString &path)
    {
        struct stat st;
        return ::stat(QFile::encodeName(path).constData(), &st) == 0 ? int(st.st_mode & 07777) : -1;
    }

    static ino_t inode(const QString &path)
    {
        struct stat st;
        return ::stat(QFile::encodeName(path).constData(), &st) == 0 ? st.st_ino : 0;
    }
};

QTEST_MAIN(TextbookTests)
#include "textbook_tests.moc"
