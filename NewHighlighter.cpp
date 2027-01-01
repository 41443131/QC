#include "NewHighlighter.h"

#include <QColor>
#include <QFont>
#include <utility>

NewHighlighter::NewHighlighter(QTextDocument *parent)
    : QSyntaxHighlighter(parent)
{
    commentFormat.setForeground(QColor("#6A9955"));
    stringFormat.setForeground(QColor("#CE9178"));
    setLanguage(CodeLanguage::Cpp);
}

void NewHighlighter::setLanguage(CodeLanguage lang)
{
    currentLang = lang;
    rules.clear();
    lineComment.clear();
    cStyleBlockComments = false;
    pythonTripleQuotes = false;

    auto addRule = [this](const QString &pattern, const QColor &color, bool bold = false) {
        QTextCharFormat fmt;
        fmt.setForeground(color);
        if (bold) {
            fmt.setFontWeight(QFont::Bold);
        }
        rules.append({QRegularExpression(pattern), fmt});
    };

    // 注意規則順序：後面的規則會覆蓋前面的。
    // 「函式呼叫」必須最先，否則 if(...)、while(...) 這類關鍵字會被染成函式顏色。
    const QString funcCall = QStringLiteral("\\b[A-Za-z_][A-Za-z0-9_]*(?=\\s*\\()");
    const QString dqString = QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\"");
    const QString sqString = QStringLiteral("'(?:[^'\\\\]|\\\\.)*'");
    const QString strings = dqString + QStringLiteral("|") + sqString;

    if (lang == CodeLanguage::Cpp || lang == CodeLanguage::C) {
        addRule(funcCall, QColor("#DCDCAA"));

        addRule(QStringLiteral("\\b(if|else|for|while|do|switch|case|default|break|continue|return|"
                               "class|struct|enum|union|typedef|public|private|protected|virtual|override|const|"
                               "constexpr|static|extern|inline|namespace|using|template|typename|new|delete|nullptr|"
                               "NULL|true|false|try|catch|throw|sizeof)\\b"),
                QColor("#569CD6"), true);

        addRule(QStringLiteral("\\b(int|long|short|unsigned|signed|char|float|double|bool|void|"
                               "auto|size_t|int8_t|int16_t|int32_t|int64_t|uint8_t|uint16_t|"
                               "uint32_t|uint64_t|FILE|QString|QVector|QList|QMap|std::string)\\b"),
                QColor("#4EC9B0"));

        addRule(QStringLiteral("\\b(0x[0-9A-Fa-f]+|[0-9]+(\\.[0-9]+)?[fFuUlL]*)\\b"), QColor("#B5CEA8"));
        addRule(QStringLiteral("^\\s*#.*"), QColor("#C586C0"));
        addRule(strings, stringFormat.foreground().color());

        lineComment = QStringLiteral("//");
        cStyleBlockComments = true;
    } else if (lang == CodeLanguage::Python) {
        addRule(funcCall, QColor("#DCDCAA"));

        addRule(QStringLiteral("\\b(and|as|assert|async|await|break|class|continue|def|del|elif|else|"
                               "except|finally|for|from|global|if|import|in|is|lambda|nonlocal|not|"
                               "or|pass|raise|return|try|while|with|yield|True|False|None)\\b"),
                QColor("#569CD6"), true);

        addRule(QStringLiteral("\\b(int|float|str|bool|list|dict|tuple|set|bytes|object|self|cls)\\b"),
                QColor("#4EC9B0"));

        addRule(QStringLiteral("@[A-Za-z_][A-Za-z0-9_]*"), QColor("#C586C0"));
        addRule(QStringLiteral("\\b(0x[0-9A-Fa-f]+|0b[01]+|[0-9]+(\\.[0-9]+)?)\\b"), QColor("#B5CEA8"));
        addRule(strings, stringFormat.foreground().color());

        lineComment = QStringLiteral("#");
        pythonTripleQuotes = true;
    } else if (lang == CodeLanguage::Java) {
        addRule(funcCall, QColor("#DCDCAA"));

        addRule(QStringLiteral("\\b(abstract|assert|break|case|catch|class|const|continue|default|do|"
                               "else|enum|extends|final|finally|for|goto|if|implements|import|instanceof|"
                               "interface|native|new|package|private|protected|public|return|static|"
                               "strictfp|super|switch|synchronized|this|throw|throws|transient|try|"
                               "volatile|while|true|false|null)\\b"),
                QColor("#569CD6"), true);

        addRule(QStringLiteral("\\b(boolean|byte|char|double|float|int|long|short|void|String|Object|"
                               "Integer|Double|Boolean|List|ArrayList|Map|HashMap)\\b"),
                QColor("#4EC9B0"));

        addRule(QStringLiteral("@[A-Za-z_][A-Za-z0-9_]*"), QColor("#C586C0"));
        addRule(QStringLiteral("\\b(0x[0-9A-Fa-f]+|[0-9]+(\\.[0-9]+)?[fFdDlL]*)\\b"), QColor("#B5CEA8"));
        addRule(strings, stringFormat.foreground().color());

        lineComment = QStringLiteral("//");
        cStyleBlockComments = true;
    }

    rehighlight();
}

void NewHighlighter::highlightBlock(const QString &text)
{
    setCurrentBlockState(Normal);
    if (currentLang == CodeLanguage::PlainText) {
        return;
    }

    for (const Rule &r : std::as_const(rules)) {
        QRegularExpressionMatchIterator it = r.pattern.globalMatch(text);
        while (it.hasNext()) {
            const QRegularExpressionMatch match = it.next();
            setFormat(match.capturedStart(), match.capturedLength(), r.format);
        }
    }

    // 逐字掃描，處理「註解 / 跨行註解 / 跨行字串」。
    // 這樣 "http://x" 裡的 // 不會被當成註解，// 註解裡的 /* 也不會誤開區塊註解。
    const int n = text.size();
    int state = previousBlockState();
    int regionStart = -1;
    QChar quote;

    if (state == BlockComment || state == TripleDouble || state == TripleSingle) {
        regionStart = 0;
    } else {
        state = Normal;
    }

    int i = 0;
    while (i < n) {
        if (state == BlockComment) {
            const int e = text.indexOf(QLatin1String("*/"), i);
            if (e < 0) { i = n; continue; }
            setFormat(regionStart, e + 2 - regionStart, commentFormat);
            state = Normal;
            i = e + 2;
            continue;
        }
        if (state == TripleDouble || state == TripleSingle) {
            const QLatin1String delim(state == TripleDouble ? "\"\"\"" : "'''");
            const int e = text.indexOf(delim, i);
            if (e < 0) { i = n; continue; }
            setFormat(regionStart, e + 3 - regionStart, stringFormat);
            state = Normal;
            i = e + 3;
            continue;
        }

        const QChar c = text.at(i);

        if (!quote.isNull()) {              // 單行字串內
            if (c == QLatin1Char('\\')) { i += 2; continue; }
            if (c == quote) quote = QChar();
            ++i;
            continue;
        }

        if (pythonTripleQuotes) {
            if (text.mid(i, 3) == QLatin1String("\"\"\"")) {
                state = TripleDouble; regionStart = i; i += 3; continue;
            }
            if (text.mid(i, 3) == QLatin1String("'''")) {
                state = TripleSingle; regionStart = i; i += 3; continue;
            }
        }

        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            ++i;
            continue;
        }

        if (!lineComment.isEmpty() && text.mid(i, lineComment.size()) == lineComment) {
            setFormat(i, n - i, commentFormat);
            return;                          // 後面整行都是註解
        }

        if (cStyleBlockComments && c == QLatin1Char('/') && i + 1 < n
            && text.at(i + 1) == QLatin1Char('*')) {
            state = BlockComment;
            regionStart = i;
            i += 2;
            continue;
        }
        ++i;
    }

    if (state != Normal) {                   // 區塊延續到下一行
        setFormat(regionStart, n - regionStart, state == BlockComment ? commentFormat : stringFormat);
        setCurrentBlockState(state);
    }
}
