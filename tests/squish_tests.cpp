#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class SquishTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void loadSquishAndPreserveLocation() {
        QTemporaryDir dir;
        const QString treePath = dir.filePath("sample_tree.json");
        const QByteArray sampleJson = R"({
          "schema_version": "1.0.0",
          "book_id": "sample",
          "metadata": { "title": "Sample Book", "author": "Author", "language": "en", "source_file": "sample.epub" },
          "stats": { "total_nodes": 7, "chapter_count": 2, "block_count": 4, "footnote_count": 0, "illustration_count": 0, "total_words": 400, "estimated_tokens": 530 },
          "footnotes": {},
          "illustrations": {},
          "root": {
            "id": "book", "node_type": "book", "depth": 0, "title": "Sample Book", "chapter_number": null,
            "representations": {
              "title": { "text": "Sample Book", "words": 2, "tokens": 3, "method": "original" },
              "gist": { "text": "Short gist of the sample book.", "words": 6, "tokens": 8, "method": "abstractive" }
            },
            "budget": { "subtree_words": 400, "subtree_tokens": 530, "min_words": 2, "min_tokens": 3 },
            "squish": { "salience": 1.0, "redundancy": 0.0, "discourse_role": "thesis", "droppable": false, "dependency_ids": [], "entities": [], "themes": [], "temporal_span": null },
            "source": { "epub_href": null, "element_id": null, "page_start": "1", "page_end": "20", "order_index": 0 },
            "children": [
              {
                "id": "book.ch-01", "node_type": "chapter", "depth": 2, "title": "Chapter 1: Beginnings", "chapter_number": 1,
                "representations": {
                  "title": { "text": "Chapter 1: Beginnings", "words": 3, "tokens": 4, "method": "original" },
                  "gist": { "text": "Chapter one introduces the hero in Scotland.", "words": 7, "tokens": 10, "method": "extractive" }
                },
                "budget": { "subtree_words": 200, "subtree_tokens": 265, "min_words": 3, "min_tokens": 4 },
                "squish": { "salience": 0.9, "redundancy": 0.1, "discourse_role": "historical_context", "droppable": false, "dependency_ids": [], "entities": [], "themes": ["childhood"], "temporal_span": null },
                "source": { "epub_href": null, "element_id": null, "page_start": "1", "page_end": "10", "order_index": 1 },
                "children": [
                  {
                    "id": "book.ch-01.p-1", "node_type": "paragraph", "depth": 4, "title": "Early days", "chapter_number": null,
                    "representations": {
                      "gist": { "text": "Born in Dunfermline in a small weaver's cottage.", "words": 8, "tokens": 11, "method": "extractive" },
                      "full": { "text": "Long opening paragraph about Dunfermline and family life that takes one hundred words in canonical count.", "words": 100, "tokens": 133, "method": "original" }
                    },
                    "budget": { "subtree_words": 100, "subtree_tokens": 133, "min_words": 8, "min_tokens": 11 },
                    "squish": { "salience": 0.85, "redundancy": 0.1, "discourse_role": "anecdote", "droppable": true, "dependency_ids": [], "entities": [], "themes": ["childhood"], "temporal_span": null },
                    "source": { "epub_href": null, "element_id": null, "page_start": "1", "page_end": "5", "order_index": 2 },
                    "children": []
                  },
                  {
                    "id": "book.ch-01.p-2", "node_type": "paragraph", "depth": 4, "title": "Voyage west", "chapter_number": null,
                    "representations": {
                      "gist": { "text": "The family sailed to America and settled in Pittsburgh.", "words": 9, "tokens": 12, "method": "extractive" },
                      "full": { "text": "Long second paragraph describing the Atlantic voyage and arrival in Allegheny City.", "words": 100, "tokens": 133, "method": "original" }
                    },
                    "budget": { "subtree_words": 100, "subtree_tokens": 133, "min_words": 9, "min_tokens": 12 },
                    "squish": { "salience": 0.8, "redundancy": 0.1, "discourse_role": "turning_point", "droppable": true, "dependency_ids": [], "entities": [], "themes": ["migration"], "temporal_span": null },
                    "source": { "epub_href": null, "element_id": null, "page_start": "6", "page_end": "10", "order_index": 3 },
                    "children": []
                  }
                ]
              },
              {
                "id": "book.ch-02", "node_type": "chapter", "depth": 2, "title": "Chapter 2: Steel", "chapter_number": 2,
                "representations": {
                  "title": { "text": "Chapter 2: Steel", "words": 3, "tokens": 4, "method": "original" },
                  "gist": { "text": "Chapter two covers Bessemer steel mills.", "words": 6, "tokens": 8, "method": "extractive" }
                },
                "budget": { "subtree_words": 200, "subtree_tokens": 265, "min_words": 3, "min_tokens": 4 },
                "squish": { "salience": 0.95, "redundancy": 0.1, "discourse_role": "turning_point", "droppable": false, "dependency_ids": [], "entities": [], "themes": ["steel"], "temporal_span": null },
                "source": { "epub_href": null, "element_id": null, "page_start": "11", "page_end": "20", "order_index": 4 },
                "children": [
                  {
                    "id": "book.ch-02.p-1", "node_type": "paragraph", "depth": 4, "title": "Bessemer converter", "chapter_number": null,
                    "representations": {
                      "gist": { "text": "Witnessing the Bessemer process changed everything.", "words": 6, "tokens": 8, "method": "extractive" },
                      "full": { "text": "Long third paragraph explaining the Bessemer steel converter in England.", "words": 100, "tokens": 133, "method": "original" }
                    },
                    "budget": { "subtree_words": 100, "subtree_tokens": 133, "min_words": 6, "min_tokens": 8 },
                    "squish": { "salience": 0.95, "redundancy": 0.1, "discourse_role": "turning_point", "droppable": true, "dependency_ids": [], "entities": [], "themes": ["steel"], "temporal_span": null },
                    "source": { "epub_href": null, "element_id": null, "page_start": "11", "page_end": "15", "order_index": 5 },
                    "children": []
                  },
                  {
                    "id": "book.ch-02.p-2", "node_type": "paragraph", "depth": 4, "title": "Edgar Thomson Works", "chapter_number": null,
                    "representations": {
                      "gist": { "text": "Building the Edgar Thomson steel rail mill.", "words": 7, "tokens": 10, "method": "extractive" },
                      "full": { "text": "Long fourth paragraph about building the Edgar Thomson steel works near Pittsburgh.", "words": 100, "tokens": 133, "method": "original" }
                    },
                    "budget": { "subtree_words": 100, "subtree_tokens": 133, "min_words": 7, "min_tokens": 10 },
                    "squish": { "salience": 0.9, "redundancy": 0.1, "discourse_role": "historical_context", "droppable": true, "dependency_ids": [], "entities": [], "themes": ["steel"], "temporal_span": null },
                    "source": { "epub_href": null, "element_id": null, "page_start": "16", "page_end": "20", "order_index": 6 },
                    "children": []
                  }
                ]
              }
            ]
          }
        })";
        QVERIFY(write(treePath, sampleJson));

        Backend backend;
        QVERIFY(backend.loadFile(treePath));
        QCOMPARE(backend.bookTitle(), QString("Sample Book"));
        QCOMPARE(backend.totalWords(), 400);

        // Start compressed, jump into Chapter 2 (word 250), and verify location
        // stays anchored while expanding to full length and compressing back down.
        backend.setTargetWords(100);
        QVERIFY(backend.renderedWords() <= 100);

        QSignalSpy spy(&backend, &Backend::anchorRestored);
        backend.jumpToWord(250);
        QCOMPARE(backend.anchorWord(), 250);
        QCOMPARE(backend.currentChapterTitle(), QString("Chapter 2: Steel"));

        backend.setTargetWords(400);
        QCOMPARE(backend.renderedWords(), 400);
        QCOMPARE(backend.anchorWord(), 250);
        QCOMPARE(backend.currentChapterTitle(), QString("Chapter 2: Steel"));
        QVERIFY(spy.count() >= 2);

        backend.setTargetWords(100);
        QVERIFY(backend.renderedWords() <= 100);
        QCOMPARE(backend.anchorWord(), 250);
        QCOMPARE(backend.currentChapterTitle(), QString("Chapter 2: Steel"));
        QVERIFY(spy.count() >= 3);

        // Local expand in place increases rendered words and marks local override.
        const int beforeWords = backend.renderedWords();
        backend.toggleExpandRow(backend.anchorRow());
        QVERIFY(backend.hasLocalOverrides());
        QVERIFY(backend.renderedWords() >= beforeWords);
        backend.resetOverrides();
        QVERIFY(!backend.hasLocalOverrides());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        const QString treePath = dir.filePath("gui_tree.json");
        QVERIFY(write(treePath, R"({
          "schema_version": "1.0.0",
          "book_id": "gui-sample",
          "metadata": { "title": "GUI Book", "author": "Author", "language": "en", "source_file": "gui.epub" },
          "stats": { "total_nodes": 3, "chapter_count": 1, "block_count": 1, "footnote_count": 0, "illustration_count": 0, "total_words": 200, "estimated_tokens": 266 },
          "footnotes": {},
          "illustrations": {},
          "root": {
            "id": "book", "node_type": "book", "depth": 0, "title": "GUI Book", "chapter_number": null,
            "representations": {
              "title": { "text": "GUI Book", "words": 2, "tokens": 3, "method": "original" },
              "gist": { "text": "Short gist of the GUI test book.", "words": 7, "tokens": 10, "method": "abstractive" }
            },
            "budget": { "subtree_words": 200, "subtree_tokens": 266, "min_words": 2, "min_tokens": 3 },
            "squish": { "salience": 1.0, "redundancy": 0.0, "discourse_role": "thesis", "droppable": false, "dependency_ids": [], "entities": [], "themes": [], "temporal_span": null },
            "source": { "epub_href": null, "element_id": null, "page_start": "1", "page_end": "5", "order_index": 0 },
            "children": [
              {
                "id": "book.ch-01", "node_type": "chapter", "depth": 2, "title": "Chapter 1: Intro", "chapter_number": 1,
                "representations": {
                  "title": { "text": "Chapter 1: Intro", "words": 3, "tokens": 4, "method": "original" },
                  "gist": { "text": "Introduction chapter gist.", "words": 3, "tokens": 4, "method": "extractive" }
                },
                "budget": { "subtree_words": 200, "subtree_tokens": 266, "min_words": 3, "min_tokens": 4 },
                "squish": { "salience": 0.9, "redundancy": 0.1, "discourse_role": "historical_context", "droppable": false, "dependency_ids": [], "entities": [], "themes": [], "temporal_span": null },
                "source": { "epub_href": null, "element_id": null, "page_start": "1", "page_end": "5", "order_index": 1 },
                "children": [
                  {
                    "id": "book.ch-01.p-1", "node_type": "paragraph", "depth": 4, "title": "First para", "chapter_number": null,
                    "representations": {
                      "gist": { "text": "Short sentence.", "words": 2, "tokens": 3, "method": "extractive" },
                      "full": { "text": "Full prose paragraph for testing expansion in the reader window.", "words": 200, "tokens": 266, "method": "original" }
                    },
                    "budget": { "subtree_words": 200, "subtree_tokens": 266, "min_words": 2, "min_tokens": 3 },
                    "squish": { "salience": 0.9, "redundancy": 0.1, "discourse_role": "anecdote", "droppable": true, "dependency_ids": [], "entities": [], "themes": [], "temporal_span": null },
                    "source": { "epub_href": null, "element_id": null, "page_start": "1", "page_end": "5", "order_index": 2 },
                    "children": []
                  }
                ]
              }
            ]
          }
        })"));

        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend;
        QVERIFY(backend.loadFile(treePath));

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *title = item(window->contentItem(), "bookTitle");
        QVERIFY(title);
        QCOMPARE(title->property("text").toString(), QString("GUI Book"));

        // Toggle chapters outline via 'T' shortcut.
        auto *outline = item(window->contentItem(), "outlinePane");
        QVERIFY(outline);
        QVERIFY(outline->isVisible());
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(!outline->isVisible());
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(outline->isVisible());

        // Help popup opens on '?' and closes on Escape.
        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(SquishTests)
#include "squish_tests.moc"
