#ifndef NEWHIGHLIGHTER_H
#define NEWHIGHLIGHTER_H

#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QRegularExpression>
#include <QVector>

enum class CodeLanguage {
    Cpp,
    C,
    Python,
    Java,
    PlainText
};

class NewHighlighter : public QSyntaxHighlighter
{
    Q_OBJECT

public:
    explicit NewHighlighter(QTextDocument *parent = nullptr);
    void setLanguage(CodeLanguage lang);
    CodeLanguage language() const { return currentLang; }

protected:
    void highlightBlock(const QString &text) override;

private:
    struct Rule
    {
        QRegularExpression pattern;
        QTextCharFormat format;
    };

    // 區塊狀態：0 = 一般、1 = /* 註解、2 = """ 字串、3 = ''' 字串
    enum BlockState { Normal = 0, BlockComment = 1, TripleDouble = 2, TripleSingle = 3 };

    CodeLanguage currentLang = CodeLanguage::Cpp;
    QVector<Rule> rules;
    QTextCharFormat commentFormat;
    QTextCharFormat stringFormat;
    QString lineComment;                 // 單行註解前綴（"//" 或 "#"）
    bool cStyleBlockComments = false;    // 支援 /* ... */
    bool pythonTripleQuotes = false;     // 支援 """ ... """ 與 ''' ... '''
};

#endif // NEWHIGHLIGHTER_H
