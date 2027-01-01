#include <QApplication>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QPainter>
#include <QTextBlock>
#include <QKeyEvent>
#include <QMenuBar>
#include <QStatusBar>
#include <QToolBar>
#include <QLineEdit>
#include <QPushButton>
#include <QComboBox>
#include <QLabel>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QSplitter>
#include <QListWidget>
#include <QGroupBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QTextStream>
#include <QMessageBox>
#include <QInputDialog>
#include <QFontDatabase>
#include <QProcess>
#include <QDesktopServices>
#include <QUrl>
#include <QSet>
#include <QFileSystemModel>
#include <QTreeView>
#include <QHeaderView>
#include <QContextMenuEvent>
#include <QRegularExpression>
#include <QAbstractItemView>
#include <QMenu>
#include <QAction>
#include <QKeySequence>
#include <QCloseEvent>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QEvent>
#include <QSaveFile>
#include <QProcessEnvironment>
#include <QScrollBar>
#include <QElapsedTimer>
#include <QModelIndex>
#include <QSignalBlocker>
#include <functional>
#include <memory>
#include "NewHighlighter.h"

// 執行耗時的 git 操作（clone / pull / push）時顯示等待游標
struct WaitCursor
{
    WaitCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
    ~WaitCursor() { QApplication::restoreOverrideCursor(); }
};

class EditorWidget : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit EditorWidget(QWidget *parent = nullptr) : QPlainTextEdit(parent)
    {
        gutter = new LineGutter(this);

        connect(this, &EditorWidget::blockCountChanged, this, &EditorWidget::updateGutterWidth);
        connect(this, &EditorWidget::updateRequest, this, &EditorWidget::updateGutter);
        connect(this, &EditorWidget::cursorPositionChanged, this, &EditorWidget::highlightActiveLine);

        updateGutterWidth(0);
        highlightActiveLine();
    }

    void setGitChangedLines(const QSet<int> &added, const QSet<int> &modified)
    {
        addedLines = added;
        modifiedLines = modified;
        gutter->update();
    }

    int gutterWidth()
    {
        int digits = 1;
        int maxLines = qMax(1, blockCount());
        while (maxLines >= 10) {
            maxLines /= 10;
            ++digits;
        }
        return 18 + fontMetrics().horizontalAdvance(QLatin1Char('8')) * digits;
    }

    void paintGutter(QPaintEvent *event)
    {
        QPainter painter(gutter);
        painter.setFont(font());
        painter.fillRect(event->rect(), QColor("#1B1F27"));

        QTextBlock block = firstVisibleBlock();
        int blockNum = block.blockNumber();
        int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
        int bottom = top + qRound(blockBoundingRect(block).height());

        while (block.isValid() && top <= event->rect().bottom()) {
            if (block.isVisible() && bottom >= event->rect().top()) {
                int line1Based = blockNum + 1;
                if (addedLines.contains(line1Based)) {
                    painter.fillRect(2, top + 1, 3, fontMetrics().height() - 2, QColor("#2EA043"));
                } else if (modifiedLines.contains(line1Based)) {
                    painter.fillRect(2, top + 1, 3, fontMetrics().height() - 2, QColor("#1F6FEB"));
                }

                bool isCurrent = (blockNum == textCursor().blockNumber());
                painter.setPen(isCurrent ? QColor("#E0E0E0") : QColor("#858585"));
                painter.drawText(6, top, gutter->width() - 12, fontMetrics().height(),
                                 Qt::AlignRight, QString::number(line1Based));
            }
            block = block.next();
            top = bottom;
            bottom = top + qRound(blockBoundingRect(block).height());
            ++blockNum;
        }
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QPlainTextEdit::resizeEvent(event);
        QRect cr = contentsRect();
        gutter->setGeometry(QRect(cr.left(), cr.top(), gutterWidth(), cr.height()));
    }

    void changeEvent(QEvent *event) override
    {
        QPlainTextEdit::changeEvent(event);
        // 字型由樣式表決定，套用後再重新計算 Tab 寬度與行號欄寬度
        if (gutter && (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)) {
            setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
            updateGutterWidth(0);
            const QRect cr = contentsRect();
            gutter->setGeometry(QRect(cr.left(), cr.top(), gutterWidth(), cr.height()));
        }
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        const int key = event->key();

        // ---- Enter：自動縮排（只看游標前的文字），{} 之間會把 } 推到下一行
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            QTextCursor c = textCursor();
            const QString lineText = c.block().text();
            const QString before = lineText.left(c.positionInBlock());
            const QString after = lineText.mid(c.positionInBlock());

            QString indent;
            for (const QChar &ch : before) {
                if (ch == QLatin1Char(' ') || ch == QLatin1Char('\t')) {
                    indent.append(ch);
                } else {
                    break;
                }
            }
            const QString trimmedBefore = before.trimmed();
            const bool opensBlock = trimmedBefore.endsWith(QLatin1Char('{'))
                                    || trimmedBefore.endsWith(QLatin1Char(':'));

            c.beginEditBlock();
            c.insertText(QStringLiteral("\n") + (opensBlock ? indent + QStringLiteral("    ") : indent));
            if (trimmedBefore.endsWith(QLatin1Char('{')) && after.startsWith(QLatin1Char('}'))) {
                const int pos = c.position();
                c.insertText(QStringLiteral("\n") + indent);
                c.setPosition(pos);
            }
            c.endEditBlock();
            setTextCursor(c);
            ensureCursorVisible();
            return;
        }

        QTextCursor c = textCursor();
        const QString block = c.block().text();
        const int pos = c.positionInBlock();
        const QChar next = pos < block.size() ? block.at(pos) : QChar();
        const QChar prev = pos > 0 ? block.at(pos - 1) : QChar();

        // ---- Backspace：刪除成對的括號 / 引號
        if (key == Qt::Key_Backspace && !c.hasSelection() && !prev.isNull() && !next.isNull()) {
            const bool pair = (prev == QLatin1Char('(') && next == QLatin1Char(')'))
                              || (prev == QLatin1Char('[') && next == QLatin1Char(']'))
                              || (prev == QLatin1Char('{') && next == QLatin1Char('}'))
                              || (prev == QLatin1Char('"') && next == QLatin1Char('"'))
                              || (prev == QLatin1Char('\'') && next == QLatin1Char('\''));
            if (pair) {
                c.beginEditBlock();
                c.deletePreviousChar();
                c.deleteChar();
                c.endEditBlock();
                setTextCursor(c);
                return;
            }
        }

        // ---- 括號 / 引號自動配對
        const QString txt = event->text();
        if (txt.size() == 1) {
            const QChar ch = txt.at(0);

            // 輸入結尾符號時，若下一個字元就是它，直接跳過而不是重複輸入
            if (!c.hasSelection() && next == ch
                && (ch == QLatin1Char(')') || ch == QLatin1Char(']') || ch == QLatin1Char('}')
                    || ch == QLatin1Char('"') || ch == QLatin1Char('\''))) {
                c.movePosition(QTextCursor::Right);
                setTextCursor(c);
                return;
            }

            QChar closing;
            if (ch == QLatin1Char('(')) closing = QLatin1Char(')');
            else if (ch == QLatin1Char('[')) closing = QLatin1Char(']');
            else if (ch == QLatin1Char('{')) closing = QLatin1Char('}');
            else if (ch == QLatin1Char('"')) closing = QLatin1Char('"');
            else if (ch == QLatin1Char('\'')) closing = QLatin1Char('\'');

            if (!closing.isNull()) {
                if (c.hasSelection()) {            // 有選取文字：用符號包起來
                    QString sel = c.selectedText();
                    sel.replace(QChar(0x2029), QLatin1Char('\n'));
                    c.insertText(QString(ch) + sel + closing);
                    setTextCursor(c);
                    return;
                }
                const bool isQuote = (ch == QLatin1Char('"') || ch == QLatin1Char('\''));
                // don't、it's 這類文字中的撇號，或緊貼單字時不自動配對
                if ((isQuote && (prev.isLetterOrNumber() || next.isLetterOrNumber()))
                    || (!isQuote && next.isLetterOrNumber())) {
                    QPlainTextEdit::keyPressEvent(event);
                    return;
                }
                c.insertText(QString(ch) + closing);
                c.movePosition(QTextCursor::Left);
                setTextCursor(c);
                return;
            }
        }

        QPlainTextEdit::keyPressEvent(event);
    }

private slots:
    void updateGutterWidth(int)
    {
        setViewportMargins(gutterWidth(), 0, 0, 0);
    }

    void highlightActiveLine()
    {
        QList<QTextEdit::ExtraSelection> selections;
        if (!isReadOnly()) {
            QTextEdit::ExtraSelection sel;
            sel.format.setBackground(QColor("#202A38"));
            sel.format.setProperty(QTextFormat::FullWidthSelection, true);
            sel.cursor = textCursor();
            sel.cursor.clearSelection();
            selections.append(sel);
        }
        setExtraSelections(selections);
    }

    void updateGutter(const QRect &rect, int dy)
    {
        if (dy) {
            gutter->scroll(0, dy);
        } else {
            gutter->update(0, rect.y(), gutter->width(), rect.height());
        }
        if (rect.contains(viewport()->rect())) {
            updateGutterWidth(0);
        }
    }

private:
    class LineGutter : public QWidget
    {
    public:
        explicit LineGutter(EditorWidget *parentEditor) : QWidget(parentEditor), editor(parentEditor) {}
        QSize sizeHint() const override { return QSize(editor->gutterWidth(), 0); }

    protected:
        void paintEvent(QPaintEvent *event) override { editor->paintGutter(event); }

    private:
        EditorWidget *editor;
    };

    QWidget *gutter = nullptr;
    QSet<int> addedLines;
    QSet<int> modifiedLines;
};

class NewMainWindow : public QMainWindow
{
    Q_OBJECT

public:
    NewMainWindow()
    {

        setStyleSheet(R"(
            QMainWindow, QWidget {
                background-color: #181A20;
                color: #D7DAE0;
                font-family: "Segoe UI", "Microsoft JhengHei UI", sans-serif;
                font-size: 10pt;
            }
            QMenuBar {
                background: #20232B; color: #D7DAE0;
                border-bottom: 1px solid #303541; padding: 5px 8px;
            }
            QMenuBar::item { padding: 6px 11px; border-radius: 5px; background: transparent; }
            QMenuBar::item:selected { background: #303746; }
            QMenu {
                background: #242833; color: #E5E7EB;
                border: 1px solid #3A4150; padding: 5px;
            }
            QMenu::item { padding: 7px 28px 7px 12px; border-radius: 4px; }
            QMenu::item:selected { background: #35445F; }
            QToolBar {
                background: #20232B; border: none; border-bottom: 1px solid #303541;
                spacing: 8px; padding: 8px 12px;
            }
            QToolBar::separator { background: #3A4050; width: 1px; margin: 4px 7px; }
            QPushButton {
                background: #303746; color: #E8EAF0;
                border: 1px solid #424B5D; border-radius: 6px;
                padding: 7px 11px; min-height: 18px;
            }
            QPushButton:hover { background: #3B465A; border-color: #62718B; }
            QPushButton:pressed { background: #26364F; }
            QPushButton:disabled { color: #737987; background: #252934; }
            QLineEdit, QComboBox {
                background: #20242D; color: #E4E7ED;
                border: 1px solid #3A4251; border-radius: 6px;
                padding: 7px 9px; selection-background-color: #46699B;
                min-height: 18px;
            }
            QLineEdit:focus, QComboBox:focus { border: 1px solid #6B9DE8; }
            QComboBox::drop-down { border: none; width: 24px; }
            QComboBox QAbstractItemView {
                background: #242833; color: #E4E7ED; selection-background-color: #354C70;
                border: 1px solid #41495A;
            }
            QGroupBox {
                background: #20242D; border: 1px solid #343B49;
                border-radius: 9px; margin-top: 15px; padding: 14px 10px 10px;
                font-weight: 600; color: #E5E9F2;
            }
            QGroupBox::title {
                subcontrol-origin: margin; left: 12px; top: 2px;
                padding: 0 7px; color: #AFC8F3;
            }
            QTreeView, QListWidget {
                background: #171A21; alternate-background-color: #1D212A;
                color: #D5D9E2; border: 1px solid #343B49; border-radius: 7px;
                padding: 5px; outline: none;
                selection-background-color: #30496C; selection-color: #FFFFFF;
            }
            QTreeView::item, QListWidget::item { padding: 5px 4px; border-radius: 4px; }
            QTreeView::item:hover, QListWidget::item:hover { background: #252D3B; }
            QHeaderView::section {
                background: #252A35; color: #AEB7C7; border: none;
                padding: 6px; font-weight: 600;
            }
            QSplitter::handle { background: #303744; }
            QSplitter::handle:horizontal { width: 5px; }
            QSplitter::handle:vertical { height: 5px; }
            QSplitter::handle:hover { background: #6B9DE8; }
            QStatusBar {
                background: #20232B; color: #AEB7C7;
                border-top: 1px solid #303541; padding: 4px 8px;
            }
            QPlainTextEdit {
                background: #151820; color: #DCE1EA;
                border: 1px solid #303744; border-radius: 6px;
                selection-background-color: #354F75;
                font-family: "Cascadia Mono", "Consolas", "DejaVu Sans Mono", "Courier New", monospace;
                font-size: 12pt;
            }
            QScrollBar:vertical { background: #1B1F27; width: 11px; margin: 2px; }
            QScrollBar::handle:vertical { background: #414A5A; min-height: 25px; border-radius: 5px; }
            QScrollBar::handle:vertical:hover { background: #5B6880; }
            QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
            QScrollBar:horizontal { background: #1B1F27; height: 11px; margin: 2px; }
            QScrollBar::handle:horizontal { background: #414A5A; min-width: 25px; border-radius: 5px; }
            QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
            QToolTip { background: #2A3140; color: #F2F4F8; border: 1px solid #52627C; padding: 5px; }
        )");
        QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        font.setPointSize(12);

        editor = new EditorWidget(this);
        editor->setFont(font);
        editor->setStyleSheet("QPlainTextEdit { background-color: #151820; color: #DCE1EA; border: none; padding: 8px; selection-background-color: #354F75; }");

        highlighter = new NewHighlighter(editor->document());

        outputConsole = new QPlainTextEdit(this);
        outputConsole->setReadOnly(true);
        outputConsole->setFont(font);
        outputConsole->setStyleSheet("QPlainTextEdit { background-color: #11141B; color: #BFC8D8; border: none; border-top: 1px solid #343B49; padding: 7px; }");
        outputConsole->setPlaceholderText("編譯、執行與 Git 操作輸出...");
        outputConsole->setMaximumBlockCount(10000);   // 輸出太多時自動丟棄舊行，避免介面卡頓

        // stdin 輸入列：程式執行中可在此輸入，按 Enter 送出（例如 cin / scanf / input()）
        stdinInput = new QLineEdit(this);
        stdinInput->setFont(font);
        stdinInput->setPlaceholderText("程式執行中在此輸入，按 Enter 送出...");
        stdinInput->setEnabled(true);
        stdinSendBtn = new QPushButton("送出輸入", this);
        stdinSendBtn->setEnabled(false);
        stdinEofBtn = new QPushButton("結束輸入 (EOF)", this);
        stdinEofBtn->setToolTip("關閉 stdin，讓讀到 EOF 才結束的程式可以結束");
        stdinEofBtn->setEnabled(false);
        QHBoxLayout *stdinLayout = new QHBoxLayout();
        stdinLayout->setContentsMargins(6, 4, 6, 6);
        stdinLayout->addWidget(new QLabel("輸入:", this));
        stdinLayout->addWidget(stdinInput, 1);
        stdinLayout->addWidget(stdinSendBtn);
        stdinLayout->addWidget(stdinEofBtn);
        QWidget *consolePanel = new QWidget(this);
        QVBoxLayout *consoleLayout = new QVBoxLayout(consolePanel);
        consoleLayout->setContentsMargins(0, 0, 0, 0);
        consoleLayout->setSpacing(0);
        consoleLayout->addWidget(outputConsole, 1);
        consoleLayout->addLayout(stdinLayout);
        connect(stdinInput, &QLineEdit::returnPressed, this, &NewMainWindow::sendStdinLine);
        connect(stdinSendBtn, &QPushButton::clicked, this, &NewMainWindow::sendStdinLine);
        connect(stdinEofBtn, &QPushButton::clicked, this, [this]() {
            if (runProc) {
                runProc->closeWriteChannel();
                appendProcessText(QByteArray("[已送出 EOF]\n"), true);
                setStdinEnabled(false);
            }
        });

        QSplitter *rightSplitter = new QSplitter(Qt::Vertical, this);
        rightSplitter->addWidget(editor);
        rightSplitter->addWidget(consolePanel);
        rightSplitter->setSizes({500, 180});

        QWidget *workspacePanel = buildWorkspacePanel();
        QWidget *gitPanel = buildGitPanel();
        refreshWorkspace();

        // 三欄式工作區：左側檔案總管、中間編輯器、右側版本控制。
        QSplitter *mainSplitter = new QSplitter(Qt::Horizontal, this);
        mainSplitter->addWidget(workspacePanel);
        mainSplitter->addWidget(rightSplitter);
        mainSplitter->addWidget(gitPanel);
        mainSplitter->setChildrenCollapsible(false);
        mainSplitter->setSizes({250, 760, 300});
        mainSplitter->setStretchFactor(0, 0);
        mainSplitter->setStretchFactor(1, 1);
        mainSplitter->setStretchFactor(2, 0);
        setCentralWidget(mainSplitter);

        buildMenus();
        buildMainToolBar();
        buildFindBar();

        connect(editor, &QPlainTextEdit::cursorPositionChanged, this, &NewMainWindow::refreshStatus);
        connect(editor->document(), &QTextDocument::modificationChanged, this, &NewMainWindow::setWindowModified);
        refreshStatus();

        resize(1440, 900);
        setMinimumSize(1050, 680);
        setWindowTitle("NewCodeEditor - Git & GitHub [*]");
    }

protected:
    void closeEvent(QCloseEvent *event) override
    {
        if (!confirmSaveChanges()) {
            event->ignore();
            return;
        }
        stopProcesses();
        event->accept();
    }

private:
    struct GitResult {
        bool started = false;
        int exitCode = -1;
        QString stdOut;
        QString stdErr;
    };

    GitResult execGit(const QStringList &args, const QString &workDir = QString())
    {
        GitResult res;
        const QString dir = workDir.isEmpty() ? repoDir : workDir;
        if (dir.isEmpty()) {
            return res;
        }

        QProcess p;
        p.setWorkingDirectory(dir);
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("GIT_TERMINAL_PROMPT", "0");      // 沒有終端機可輸入帳密時直接失敗，避免整個介面卡住
        env.insert("GIT_MERGE_AUTOEDIT", "no");      // 合併時不要開啟文字編輯器
        p.setProcessEnvironment(env);

        QStringList fullArgs;
        fullArgs << "-c" << "core.quotepath=false" << args;   // 中文檔名不要被轉成 \346\...
        p.start("git", fullArgs);
        if (!p.waitForStarted()) {
            return res;
        }
        res.started = true;
        p.waitForFinished(-1);
        res.exitCode = p.exitCode();
        res.stdOut = QString::fromUtf8(p.readAllStandardOutput());
        res.stdErr = QString::fromUtf8(p.readAllStandardError());
        return res;
    }

    // ===== 左側：檔案總管 =====
    QWidget *buildWorkspacePanel()
    {
        QWidget *panel = new QWidget(this);
        panel->setObjectName("explorerPanel");

        QVBoxLayout *root = new QVBoxLayout(panel);
        root->setContentsMargins(12, 12, 12, 12);
        root->setSpacing(10);

        QGroupBox *group = new QGroupBox("檔案總管", panel);
        QVBoxLayout *layout = new QVBoxLayout(group);

        workspacePathLabel = new QLabel("尚未開啟資料夾", group);
        workspacePathLabel->setWordWrap(true);
        layout->addWidget(workspacePathLabel);

        QHBoxLayout *btnRow = new QHBoxLayout();
        QPushButton *newFileBtn = new QPushButton("+ 檔案", group);
        QPushButton *newFolderBtn = new QPushButton("+ 資料夾", group);
        btnRow->addWidget(newFileBtn);
        btnRow->addWidget(newFolderBtn);
        layout->addLayout(btnRow);

        workspaceModel = new QFileSystemModel(this);
        workspaceModel->setFilter(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot);

        workspaceTree = new QTreeView(group);
        workspaceTree->setModel(workspaceModel);
        workspaceTree->setHeaderHidden(true);
        for (int col = 1; col < workspaceModel->columnCount(); ++col) {
            workspaceTree->hideColumn(col);
        }
        workspaceTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
        workspaceTree->setContextMenuPolicy(Qt::CustomContextMenu);
        workspaceTree->setVisible(false);
        layout->addWidget(workspaceTree, 1);

        root->addWidget(group, 1);

        connect(newFileBtn, &QPushButton::clicked, this, [this]() { createWorkspaceEntry(false); });
        connect(newFolderBtn, &QPushButton::clicked, this, [this]() { createWorkspaceEntry(true); });
        connect(workspaceTree, &QTreeView::doubleClicked, this, &NewMainWindow::workspaceItemActivated);
        connect(workspaceTree, &QWidget::customContextMenuRequested, this, &NewMainWindow::showWorkspaceMenu);

        return panel;
    }

    void refreshWorkspace()
    {
        if (!workspaceTree) return;
        if (repoDir.isEmpty()) {
            workspacePathLabel->setText("尚未開啟資料夾");
            workspaceTree->setVisible(false);
            return;
        }
        workspacePathLabel->setText(QDir::toNativeSeparators(repoDir));
        workspaceModel->setRootPath(repoDir);
        workspaceTree->setRootIndex(workspaceModel->index(repoDir));
        workspaceTree->setVisible(true);
    }

    void selectInWorkspace(const QString &path)
    {
        if (!workspaceTree || repoDir.isEmpty()) return;
        const QModelIndex idx = workspaceModel->index(path);
        if (idx.isValid()) {
            workspaceTree->setCurrentIndex(idx);
            workspaceTree->scrollTo(idx);
        }
    }

    static bool isValidEntryName(const QString &name)
    {
        if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) return false;
        static const QRegularExpression bad(QStringLiteral("[\\\\/:*?\"<>|]"));
        return !name.contains(bad);
    }

    static bool isSameOrInside(const QString &path, const QString &folder)
    {
        const QString a = QDir::cleanPath(path);
        const QString f = QDir::cleanPath(folder);
#ifdef Q_OS_WIN
        const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
        const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
        return a.compare(f, cs) == 0 || a.startsWith(f + QLatin1Char('/'), cs);
    }

    QString targetDirForNewEntry()
    {
        const QModelIndex idx = workspaceTree->currentIndex();
        if (idx.isValid()) {
            const QFileInfo info = workspaceModel->fileInfo(idx);
            return info.isDir() ? info.absoluteFilePath() : info.absolutePath();
        }
        return repoDir;
    }

    void workspaceItemActivated(const QModelIndex &idx)
    {
        if (!idx.isValid() || workspaceModel->isDir(idx)) return;   // 資料夾由樹狀檢視自行展開/收合
        loadFileIntoEditor(workspaceModel->filePath(idx));
    }

    void showWorkspaceMenu(const QPoint &pos)
    {
        if (repoDir.isEmpty()) return;
        const QModelIndex idx = workspaceTree->indexAt(pos);
        workspaceTree->setCurrentIndex(idx);          // 點在空白處時 idx 無效 = 以專案根目錄為目標

        QMenu menu(this);
        QAction *newFileAct = menu.addAction("新增檔案...");
        QAction *newFolderAct = menu.addAction("新增資料夾...");
        menu.addSeparator();
        QAction *renameAct = nullptr;
        QAction *deleteAct = nullptr;
        if (idx.isValid()) {
            renameAct = menu.addAction("重新命名...");
            deleteAct = menu.addAction("刪除...");
            menu.addSeparator();
        }
        QAction *revealAct = menu.addAction("在檔案總管中顯示");

        QAction *chosen = menu.exec(workspaceTree->viewport()->mapToGlobal(pos));
        if (!chosen) return;

        if (chosen == newFileAct) createWorkspaceEntry(false);
        else if (chosen == newFolderAct) createWorkspaceEntry(true);
        else if (chosen == renameAct) renameWorkspaceEntry(idx);
        else if (chosen == deleteAct) deleteWorkspaceEntry(idx);
        else if (chosen == revealAct) revealInFileManager(idx.isValid() ? workspaceModel->filePath(idx) : repoDir);
    }

    void createWorkspaceEntry(bool isFolder)
    {
        if (repoDir.isEmpty()) {
            QMessageBox::information(this, "提示", "請先開啟專案資料夾。");
            return;
        }
        const QString dir = targetDirForNewEntry();
        bool ok = false;
        const QString name = QInputDialog::getText(this, isFolder ? "新增資料夾" : "新增檔案",
                                                   "名稱:", QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        if (!isValidEntryName(name)) {
            QMessageBox::warning(this, "錯誤", "名稱不可包含 \\ / : * ? \" < > | 等字元。");
            return;
        }
        const QString path = QDir(dir).filePath(name);
        if (QFileInfo::exists(path)) {
            QMessageBox::warning(this, "錯誤", "同名的檔案或資料夾已存在。");
            return;
        }

        if (isFolder) {
            if (!QDir().mkpath(path)) {
                QMessageBox::warning(this, "錯誤", "無法建立資料夾。");
                return;
            }
        } else {
            if (!confirmSaveChanges()) return;
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly)) {
                QMessageBox::warning(this, "錯誤", "無法建立檔案：" + f.errorString());
                return;
            }
            f.close();
            loadFileIntoEditor(path, true);
        }
        refreshGitState();
    }

    void remapActivePath(const QString &oldPath, const QString &newPath)
    {
        if (activePath.isEmpty() || !isSameOrInside(activePath, oldPath)) return;
        const QString cleanActive = QDir::cleanPath(activePath);
        const QString cleanOld = QDir::cleanPath(oldPath);
        activePath = QDir::cleanPath(newPath) + cleanActive.mid(cleanOld.size());
        setLanguageByExtension(activePath);
        setWindowTitle("NewCodeEditor - " + activePath + " [*]");
    }

    void renameWorkspaceEntry(const QModelIndex &idx)
    {
        if (!idx.isValid()) return;
        const QFileInfo info = workspaceModel->fileInfo(idx);
        bool ok = false;
        const QString name = QInputDialog::getText(this, "重新命名", "新名稱:", QLineEdit::Normal,
                                                   info.fileName(), &ok).trimmed();
        if (!ok || name.isEmpty() || name == info.fileName()) return;
        if (!isValidEntryName(name)) {
            QMessageBox::warning(this, "錯誤", "名稱不可包含 \\ / : * ? \" < > | 等字元。");
            return;
        }
        const QString oldPath = info.absoluteFilePath();
        const QString newPath = QDir(info.absolutePath()).filePath(name);
        if (QFileInfo::exists(newPath)) {
            QMessageBox::warning(this, "錯誤", "同名的檔案或資料夾已存在。");
            return;
        }
        if (!QDir().rename(oldPath, newPath)) {
            QMessageBox::warning(this, "錯誤", "重新命名失敗（檔案可能正被其他程式使用）。");
            return;
        }
        remapActivePath(oldPath, newPath);
        refreshGitState();
    }

    void deleteWorkspaceEntry(const QModelIndex &idx)
    {
        if (!idx.isValid()) return;
        const QFileInfo info = workspaceModel->fileInfo(idx);
        const QString path = info.absoluteFilePath();
        const QString what = info.isDir() ? "資料夾（含其中所有內容）" : "檔案";
        if (QMessageBox::question(this, "確認刪除",
                                  QString("確定要刪除%1「%2」嗎？").arg(what, info.fileName())) != QMessageBox::Yes) {
            return;
        }

        bool ok = false;
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        ok = QFile::moveToTrash(path);               // 優先放進資源回收筒，可以復原
#endif
        if (!ok) {
            ok = info.isDir() ? QDir(path).removeRecursively() : QFile::remove(path);
        }
        if (!ok) {
            QMessageBox::warning(this, "錯誤", "刪除失敗（檔案可能正被其他程式使用）。");
            return;
        }

        // 目前開啟的檔案被刪掉：內容保留在編輯器裡，標記為未儲存，下次儲存會要求選擇路徑
        if (!activePath.isEmpty() && isSameOrInside(activePath, path)) {
            activePath.clear();
            editor->document()->setModified(true);
            editor->setGitChangedLines({}, {});
            setWindowTitle("NewCodeEditor - 未命名 [*]");
        }
        refreshGitState();
    }

    void revealInFileManager(const QString &path)
    {
#ifdef Q_OS_WIN
        QProcess::startDetached("explorer.exe", {"/select," + QDir::toNativeSeparators(path)});
#else
        const QFileInfo info(path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? info.absoluteFilePath() : info.absolutePath()));
#endif
    }

    // ===== 右側：Git 面板 =====
    QWidget *buildGitPanel()
    {
        QWidget *panel = new QWidget(this);
        panel->setObjectName("gitPanel");

        QVBoxLayout *root = new QVBoxLayout(panel);
        root->setContentsMargins(12, 12, 12, 12);
        root->setSpacing(10);

        // 1. 儲存庫與 GitHub 連線
        QGroupBox *repoGroup = new QGroupBox("1. 儲存庫與 GitHub", panel);
        QVBoxLayout *repoLayout = new QVBoxLayout(repoGroup);

        repoPathLabel = new QLabel("尚未開啟資料夾", repoGroup);
        repoPathLabel->setWordWrap(true);
        repoLayout->addWidget(repoPathLabel);

        QHBoxLayout *repoBtnRow = new QHBoxLayout();
        QPushButton *openRepoBtn = new QPushButton("開啟專案資料夾", repoGroup);
        QPushButton *initGitBtn = new QPushButton("初始化 Git", repoGroup);
        repoBtnRow->addWidget(openRepoBtn);
        repoBtnRow->addWidget(initGitBtn);
        repoLayout->addLayout(repoBtnRow);

        QPushButton *cloneBtn = new QPushButton("從 GitHub 複製專案 (Clone)...", repoGroup);
        repoLayout->addWidget(cloneBtn);

        remoteUrlInput = new QLineEdit(repoGroup);
        remoteUrlInput->setPlaceholderText("貼上 GitHub 網址 (https://github.com/帳號/專案.git)");
        repoLayout->addWidget(remoteUrlInput);

        QHBoxLayout *remoteRow = new QHBoxLayout();
        QPushButton *bindRemoteBtn = new QPushButton("綁定 GitHub", repoGroup);
        QPushButton *openGithubBtn = new QPushButton("在瀏覽器開啟 GitHub", repoGroup);
        remoteRow->addWidget(bindRemoteBtn);
        remoteRow->addWidget(openGithubBtn);
        repoLayout->addLayout(remoteRow);

        root->addWidget(repoGroup);

        // 2. 分支與檔案變更
        QGroupBox *changesGroup = new QGroupBox("2. 分支與變更檔案", panel);
        QVBoxLayout *changesLayout = new QVBoxLayout(changesGroup);

        QHBoxLayout *branchRow = new QHBoxLayout();
        branchCombo = new QComboBox(changesGroup);
        QPushButton *newBranchBtn = new QPushButton("+ 新分支", changesGroup);
        QPushButton *refreshBtn = new QPushButton("重新整理", changesGroup);
        branchRow->addWidget(branchCombo, 1);
        branchRow->addWidget(newBranchBtn);
        branchRow->addWidget(refreshBtn);
        changesLayout->addLayout(branchRow);

        statusList = new QListWidget(changesGroup);
        statusList->setToolTip("雙擊檔案可直接在右側編輯器開啟");
        changesLayout->addWidget(statusList);

        root->addWidget(changesGroup, 1);

        // 3. 提交與同步到 GitHub
        QGroupBox *syncGroup = new QGroupBox("3. 提交與同步到 GitHub", panel);
        QVBoxLayout *syncLayout = new QVBoxLayout(syncGroup);

        commitMsgInput = new QLineEdit(syncGroup);
        commitMsgInput->setPlaceholderText("輸入本次修改說明 (Commit Message)...");
        syncLayout->addWidget(commitMsgInput);

        QPushButton *commitBtn = new QPushButton("暫存全部並提交 (Stage All & Commit)", syncGroup);
        syncLayout->addWidget(commitBtn);

        QHBoxLayout *pushPullRow = new QHBoxLayout();
        QPushButton *pullBtn = new QPushButton("↓ 拉取更新 (Pull)", syncGroup);
        QPushButton *pushBtn = new QPushButton("↑ 推送到 GitHub (Push)", syncGroup);
        pushPullRow->addWidget(pullBtn);
        pushPullRow->addWidget(pushBtn);
        syncLayout->addLayout(pushPullRow);

        QPushButton *logBtn = new QPushButton("查看最近提交紀錄 (Log)", syncGroup);
        syncLayout->addWidget(logBtn);

        root->addWidget(syncGroup);

        connect(openRepoBtn, &QPushButton::clicked, this, &NewMainWindow::chooseRepoFolder);
        connect(initGitBtn, &QPushButton::clicked, this, &NewMainWindow::initGitRepo);
        connect(cloneBtn, &QPushButton::clicked, this, &NewMainWindow::cloneFromGithub);
        connect(bindRemoteBtn, &QPushButton::clicked, this, &NewMainWindow::bindGithubRemote);
        connect(openGithubBtn, &QPushButton::clicked, this, &NewMainWindow::openGithubInBrowser);
        connect(refreshBtn, &QPushButton::clicked, this, &NewMainWindow::refreshGitState);
        connect(newBranchBtn, &QPushButton::clicked, this, &NewMainWindow::createNewBranch);
        connect(branchCombo, QOverload<int>::of(&QComboBox::activated), this, &NewMainWindow::switchBranch);
        connect(statusList, &QListWidget::itemDoubleClicked, this, &NewMainWindow::openChangedFileFromList);
        connect(commitBtn, &QPushButton::clicked, this, &NewMainWindow::stageAllAndCommit);
        connect(pullBtn, &QPushButton::clicked, this, &NewMainWindow::gitPull);
        connect(pushBtn, &QPushButton::clicked, this, &NewMainWindow::gitPush);
        connect(logBtn, &QPushButton::clicked, this, &NewMainWindow::showGitLog);

        return panel;
    }

    void buildMenus()
    {
        QMenu *fileMenu = menuBar()->addMenu("檔案(&F)");

        QAction *openFolderAct = fileMenu->addAction("開啟專案資料夾(&D)...");
        connect(openFolderAct, &QAction::triggered, this, &NewMainWindow::chooseRepoFolder);

        QAction *newAction = fileMenu->addAction("新增檔案(&N)");
        newAction->setShortcut(QKeySequence::New);
        connect(newAction, &QAction::triggered, this, &NewMainWindow::newFile);

        QAction *openAction = fileMenu->addAction("開啟檔案(&O)...");
        openAction->setShortcut(QKeySequence::Open);
        connect(openAction, &QAction::triggered, this, &NewMainWindow::openFile);

        QAction *saveAction = fileMenu->addAction("儲存(&S)");
        saveAction->setShortcut(QKeySequence::Save);
        connect(saveAction, &QAction::triggered, this, &NewMainWindow::saveFile);

        QAction *saveAsAction = fileMenu->addAction("另存新檔(&A)...");
        saveAsAction->setShortcut(QKeySequence::SaveAs);
        connect(saveAsAction, &QAction::triggered, this, &NewMainWindow::saveFileAs);

        QMenu *editMenu = menuBar()->addMenu("編輯(&E)");
        QAction *findAction = editMenu->addAction("尋找 / 取代(&F)");
        findAction->setShortcut(QKeySequence::Find);
        connect(findAction, &QAction::triggered, this, [this]() {
            findBar->setVisible(true);
            findInput->setFocus();
            findInput->selectAll();
        });

        QAction *commentAction = editMenu->addAction("註解 / 取消註解該行");
        commentAction->setShortcut(QKeySequence("Ctrl+/"));
        connect(commentAction, &QAction::triggered, this, &NewMainWindow::toggleComment);
        QAction *dupAction = editMenu->addAction("複製目前行");
        dupAction->setShortcut(QKeySequence("Ctrl+D"));
        connect(dupAction, &QAction::triggered, this, &NewMainWindow::duplicateLine);
        QAction *zoomInAction = editMenu->addAction("放大字型");
        zoomInAction->setShortcut(QKeySequence("Ctrl+="));
        connect(zoomInAction, &QAction::triggered, this, [this]() { adjustEditorFont(1); });
        QAction *zoomOutAction = editMenu->addAction("縮小字型");
        zoomOutAction->setShortcut(QKeySequence("Ctrl+-"));
        connect(zoomOutAction, &QAction::triggered, this, [this]() { adjustEditorFont(-1); });

        QMenu *runMenu = menuBar()->addMenu("建置與執行(&R)");
        QAction *compileAction = runMenu->addAction("編譯(&C)");
        compileAction->setShortcut(QKeySequence(Qt::Key_F9));
        connect(compileAction, &QAction::triggered, this, [this]() { buildAndRun(false); });

        QAction *runAction = runMenu->addAction("編譯並執行(&R)");
        runAction->setShortcut(QKeySequence(Qt::Key_F5));
        connect(runAction, &QAction::triggered, this, [this]() { buildAndRun(true); });

        QAction *stopAction = runMenu->addAction("停止(&S)");
        stopAction->setShortcut(QKeySequence("Shift+F5"));
        connect(stopAction, &QAction::triggered, this, &NewMainWindow::stopProcesses);
    }

    void buildMainToolBar()
    {
        QToolBar *bar = addToolBar("工具列");
        bar->setMovable(false);

        bar->addWidget(new QLabel(" 語言類型: ", bar));
        langCombo = new QComboBox(bar);
        langCombo->addItem("C++ (.cpp)", static_cast<int>(CodeLanguage::Cpp));
        langCombo->addItem("C (.c)", static_cast<int>(CodeLanguage::C));
        langCombo->addItem("Python (.py)", static_cast<int>(CodeLanguage::Python));
        langCombo->addItem("Java (.java)", static_cast<int>(CodeLanguage::Java));
        langCombo->addItem("純文字 (.txt)", static_cast<int>(CodeLanguage::PlainText));
        bar->addWidget(langCombo);

        connect(langCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
            auto lang = static_cast<CodeLanguage>(langCombo->itemData(index).toInt());
            highlighter->setLanguage(lang);
            refreshStatus();
        });

        bar->addSeparator();

        QPushButton *compileBtn = new QPushButton("編譯 (F9)", bar);
        QPushButton *runBtn = new QPushButton("編譯並執行 (F5)", bar);
        QPushButton *clearOutBtn = new QPushButton("清除輸出", bar);

        stopBtn = new QPushButton("停止", bar);
        stopBtn->setEnabled(false);

        bar->addWidget(compileBtn);
        bar->addWidget(runBtn);
        bar->addWidget(stopBtn);
        bar->addWidget(clearOutBtn);

        connect(compileBtn, &QPushButton::clicked, this, [this]() { buildAndRun(false); });
        connect(runBtn, &QPushButton::clicked, this, [this]() { buildAndRun(true); });
        connect(stopBtn, &QPushButton::clicked, this, &NewMainWindow::stopProcesses);
        connect(clearOutBtn, &QPushButton::clicked, outputConsole, &QPlainTextEdit::clear);
    }

    void buildFindBar()
    {
        findBar = new QToolBar("尋找與取代", this);
        findBar->setMovable(false);
        findBar->hide();

        QWidget *panel = new QWidget(findBar);
        QHBoxLayout *layout = new QHBoxLayout(panel);
        layout->setContentsMargins(6, 4, 6, 4);

        findInput = new QLineEdit(panel);
        findInput->setPlaceholderText("尋找...");

        replaceInput = new QLineEdit(panel);
        replaceInput->setPlaceholderText("取代為...");

        QPushButton *nextBtn = new QPushButton("下一個", panel);
        QPushButton *replaceBtn = new QPushButton("取代", panel);
        QPushButton *closeBtn = new QPushButton("✕", panel);

        layout->addWidget(findInput);
        layout->addWidget(replaceInput);
        layout->addWidget(nextBtn);
        layout->addWidget(replaceBtn);
        layout->addWidget(closeBtn);

        findBar->addWidget(panel);
        addToolBarBreak(Qt::TopToolBarArea);
        addToolBar(Qt::TopToolBarArea, findBar);

        connect(nextBtn, &QPushButton::clicked, this, &NewMainWindow::findNext);
        connect(findInput, &QLineEdit::returnPressed, this, &NewMainWindow::findNext);
        connect(replaceBtn, &QPushButton::clicked, this, &NewMainWindow::replaceCurrent);
        connect(closeBtn, &QPushButton::clicked, findBar, &QToolBar::hide);
    }

    bool confirmSaveChanges()
    {
        if (!editor->document()->isModified()) return true;
        QMessageBox box(this);
        box.setWindowTitle("尚未儲存");
        box.setText("目前檔案有尚未儲存的修改，要先儲存嗎？");
        box.setStandardButtons(QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        box.setDefaultButton(QMessageBox::Save);
        const int result = box.exec();
        if (result == QMessageBox::Save) return saveFile();
        return result == QMessageBox::Discard;
    }

    void chooseRepoFolder()
    {
        QString dir = QFileDialog::getExistingDirectory(this, "選擇專案資料夾", repoDir);
        if (dir.isEmpty()) {
            return;
        }
        if (QDir(dir).absolutePath() != repoDir && !confirmSaveChanges()) return;
        setRepositoryFolder(dir);
    }

    void setRepositoryFolder(const QString &dir)
    {
        repoDir = QDir(dir).absolutePath();
        repoPathLabel->setText("資料夾: " + repoDir);
        refreshWorkspace();
        refreshGitState();
    }

    void initGitRepo()
    {
        if (repoDir.isEmpty()) {
            chooseRepoFolder();
            if (repoDir.isEmpty()) return;
        }
        GitResult r = execGit({"init", "-b", "main"});
        if (!r.started) {
            QMessageBox::warning(this, "錯誤", "找不到 git.exe，請先安裝 Git for Windows。");
            return;
        }
        if (r.exitCode != 0) {
            r = execGit({"init"});
        }
        logGitResult("初始化 Git", r);
        refreshGitState();
    }

    void cloneFromGithub()
    {
        bool ok = false;
        QString url = QInputDialog::getText(
            this, "從 GitHub 複製專案",
            "請貼上 GitHub Repository 網址 (HTTPS):",
            QLineEdit::Normal, "https://github.com/", &ok).trimmed();
        if (!ok || url.isEmpty()) {
            return;
        }

        QString parentDir = QFileDialog::getExistingDirectory(this, "選擇要存放專案的資料夾");
        if (parentDir.isEmpty()) {
            return;
        }

        runGitAsync("Clone", {"clone", url}, parentDir, [this, url, parentDir](const GitResult &r) {
            if (r.exitCode != 0) return;
            QString repoName = url;
            while (repoName.endsWith('/')) repoName.chop(1);
            repoName = repoName.section(QRegularExpression("[/:]"), -1);
            if (repoName.endsWith(".git")) repoName.chop(4);
            const QString clonedPath = QDir(parentDir).filePath(repoName);
            if (QDir(clonedPath).exists() && confirmSaveChanges()) {
                setRepositoryFolder(clonedPath);
            }
        });
    }

    void bindGithubRemote()
    {
        if (repoDir.isEmpty()) {
            QMessageBox::information(this, "提示", "請先開啟或初始化專案資料夾。");
            return;
        }
        QString url = remoteUrlInput->text().trimmed();
        if (url.isEmpty()) {
            QMessageBox::information(this, "提示", "請先在上方輸入框貼上 GitHub 專案網址。");
            return;
        }

        GitResult check = execGit({"remote", "get-url", "origin"});
        GitResult r = (check.exitCode == 0)
            ? execGit({"remote", "set-url", "origin", url})
            : execGit({"remote", "add", "origin", url});
        logGitResult("設定遠端 origin", r);
        refreshGitState();
    }

    void openGithubInBrowser()
    {
        QString rawUrl = remoteUrlInput->text().trimmed();
        if (rawUrl.isEmpty()) {
            QDesktopServices::openUrl(QUrl("https://github.com"));
            return;
        }

        QString webUrl = rawUrl;
        if (webUrl.startsWith("git@github.com:")) {
            webUrl.replace("git@github.com:", "https://github.com/");
        }
        if (webUrl.endsWith(".git")) {
            webUrl.chop(4);
        }
        QDesktopServices::openUrl(QUrl(webUrl));
    }

    void createNewBranch()
    {
        if (repoDir.isEmpty()) return;
        bool ok = false;
        QString name = QInputDialog::getText(this, "建立新分支", "輸入新分支名稱:", QLineEdit::Normal, "", &ok).trimmed();
        if (!ok || name.isEmpty()) return;

        GitResult r = execGit({"checkout", "-b", name});
        logGitResult("建立並切換分支", r);
        refreshGitState();
    }

    void switchBranch(int index)
    {
        if (repoDir.isEmpty() || index < 0) return;
        QString branchName = branchCombo->itemText(index).trimmed();
        if (branchName.isEmpty()) return;

        if (!confirmSaveChanges()) {
            refreshGitState();                       // 取消：把下拉選單還原成目前的分支
            return;
        }
        const bool discarded = editor->document()->isModified();

        GitResult r = execGit({"checkout", branchName});
        logGitResult("切換分支至 " + branchName, r);
        if (r.exitCode == 0) {
            if (discarded) editor->document()->setModified(false);
            reloadActiveFile();                      // 切換分支後磁碟上的檔案內容可能不同
        }
        refreshGitState();
    }

    void openChangedFileFromList(QListWidgetItem *item)
    {
        if (!item || repoDir.isEmpty()) return;
        QString relPath = item->data(Qt::UserRole).toString();
        if (relPath.isEmpty()) return;

        // git status 的路徑是相對於儲存庫根目錄，不是目前開啟的資料夾
        QString fullPath = QDir(gitRoot.isEmpty() ? repoDir : gitRoot).filePath(relPath);
        if (QFileInfo::exists(fullPath)) {
            loadFileIntoEditor(fullPath);
        }
    }

    void stageAllAndCommit()
    {
        if (repoDir.isEmpty()) {
            QMessageBox::information(this, "提示", "請先開啟專案資料夾。");
            return;
        }
        if (!activePath.isEmpty() && editor->document()->isModified()) {
            saveFile();
        }

        QString msg = commitMsgInput->text().trimmed();
        if (msg.isEmpty()) {
            QMessageBox::information(this, "提示", "請輸入修改說明 (Commit Message)。");
            commitMsgInput->setFocus();
            return;
        }

        if (!ensureGitIdentity()) {
            return;
        }

        GitResult addRes = execGit({"add", "-A"});
        if (addRes.exitCode != 0) {
            logGitResult("git add 失敗", addRes);
            if (addRes.stdErr.contains("does not have a commit checked out")) {
                outputConsole->appendPlainText("[提示] 上面列出的資料夾自己含有 .git，請把該資料夾內的 .git 刪除（或搬走）後再提交。");
            }
            return;
        }

        if (addRes.stdErr.contains("embedded git repository")) {
            const auto btn = QMessageBox::warning(this, "發現巢狀 Git 倉庫",
                "專案裡有資料夾自己含有 .git（例如先前在那個資料夾單獨執行過「初始化 Git」或 clone）。\n\n"
                "如果繼續，該資料夾只會被記錄成一個空連結，裡面的檔案不會被提交，GitHub 上看到的會是空的。\n\n"
                "建議取消，把該資料夾內的 .git 資料夾刪除（或搬走）後再提交。\n\n仍要繼續提交嗎？",
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (btn != QMessageBox::Yes) {
                execGit({"reset", "-q"});          // 取消暫存，維持原狀
                outputConsole->appendPlainText("[已取消提交] 請先處理含有 .git 的巢狀資料夾：\n" + addRes.stdErr.trimmed());
                refreshGitState();
                return;
            }
        }

        GitResult commitRes = execGit({"commit", "-m", msg});
        logGitResult("提交版本 (Commit)", commitRes);
        if (commitRes.exitCode == 0) {
            commitMsgInput->clear();
        }
        refreshGitState();
    }

    // 提交前確認 git 知道「你是誰」；缺少時詢問並寫入全域設定（等同 git config --global）
    bool ensureGitIdentity()
    {
        QString name = execGit({"config", "user.name"}).stdOut.trimmed();
        QString email = execGit({"config", "user.email"}).stdOut.trimmed();
        if (!name.isEmpty() && !email.isEmpty()) {
            return true;
        }

        bool ok = false;
        if (name.isEmpty()) {
            name = QInputDialog::getText(this, "設定 Git 身分", "Git 還不知道你是誰，請輸入你的名字 (user.name):",
                                         QLineEdit::Normal, QString(), &ok).trimmed();
            if (!ok || name.isEmpty()) return false;
        }
        if (email.isEmpty()) {
            email = QInputDialog::getText(this, "設定 Git 身分", "請輸入你的 Email (user.email)，建議與 GitHub 帳號相同:",
                                          QLineEdit::Normal, QString(), &ok).trimmed();
            if (!ok || email.isEmpty()) return false;
        }

        GitResult r1 = execGit({"config", "--global", "user.name", name});
        GitResult r2 = execGit({"config", "--global", "user.email", email});
        if (r1.exitCode != 0 || r2.exitCode != 0) {
            logGitResult("設定 Git 身分失敗", r1.exitCode != 0 ? r1 : r2);
            return false;
        }
        outputConsole->appendPlainText("[已設定 Git 身分] " + name + " <" + email + ">");
        return true;
    }

    void gitPull()
    {
        if (repoDir.isEmpty()) return;
        QString branch = branchCombo->currentText().trimmed();
        if (branch.isEmpty()) branch = "main";

        runGitAsync("Pull", {"pull", "--no-rebase", "--no-edit", "origin", branch}, QString(), [this](const GitResult &) {
            reloadActiveFile();
            refreshGitState();
        });
    }

    void gitPush()
    {
        if (repoDir.isEmpty()) return;
        if (remoteUrlInput->text().trimmed().isEmpty()) {
            QMessageBox::information(this, "提示", "尚未設定 GitHub 遠端網址，請先在上方貼上網址並點「綁定 GitHub」。");
            return;
        }

        QString branch = branchCombo->currentText().trimmed();
        if (branch.isEmpty()) branch = "main";

        doPush(branch, true);
    }

    void doPush(const QString &branch, bool offerRecovery)
    {
        runGitAsync("Push", {"push", "-u", "origin", branch}, QString(), [this, branch, offerRecovery](const GitResult &r) {
            refreshGitState();
            if (r.exitCode == 0 || !offerRecovery) return;
            if (r.stdErr.contains("fetch first") || r.stdErr.contains("non-fast-forward")) {
                const auto btn = QMessageBox::question(this, "遠端有本機沒有的內容",
                    "GitHub 上已經有本機沒有的提交（例如建立倉庫時自動產生的 README）。\n\n"
                    "要先拉取並合併，再自動重新推送嗎？");
                if (btn == QMessageBox::Yes) pullThenPush(branch, false);
            }
        });
    }

    void pullThenPush(const QString &branch, bool allowUnrelated)
    {
        QStringList args{"pull", "--no-rebase", "--no-edit"};
        if (allowUnrelated) args << "--allow-unrelated-histories";
        args << "origin" << branch;
        runGitAsync("Pull", args, QString(), [this, branch, allowUnrelated](const GitResult &r) {
            reloadActiveFile();
            refreshGitState();
            if (r.exitCode == 0) {
                doPush(branch, false);
                return;
            }
            if (!allowUnrelated && r.stdErr.contains("unrelated histories")) {
                const auto btn = QMessageBox::question(this, "兩邊歷史互相獨立",
                    "本機倉庫與 GitHub 上的倉庫沒有共同的歷史（本機是新建的）。\n\n"
                    "要允許把兩邊合併在一起嗎？（一般第一次綁定已有 README 的倉庫都需要這樣做）");
                if (btn == QMessageBox::Yes) pullThenPush(branch, true);
                return;
            }
            outputConsole->appendPlainText("[提示] 合併失敗或有衝突。請開啟變更清單中標示的檔案解決衝突，"
                                           "存檔後再「暫存全部並提交」，然後重新推送。");
        });
    }

    // 以非同步方式執行 git（clone / pull / push 這類會等網路或登入的操作）：
    // 介面不會被鎖住，輸出即時顯示。
    void runGitAsync(const QString &title, const QStringList &args, const QString &workDir,
                     std::function<void(const GitResult &)> onDone)
    {
        if (gitProc) {
            outputConsole->appendPlainText("[提示] 上一個 Git 網路操作尚未結束，請稍候，或按「停止」。");
            return;
        }
        const QString dir = workDir.isEmpty() ? repoDir : workDir;
        if (dir.isEmpty()) return;

        outputConsole->appendPlainText("=== " + title + " === (若跳出瀏覽器登入視窗，請完成登入；程式仍可操作)");
        outputConsole->appendPlainText("> git " + args.join(' '));
        outputConsole->appendPlainText(QString());      // 讓後續輸出從新的一行開始

        QProcess *p = new QProcess(this);
        gitProc = p;
        stopRequested = false;
        updateStopEnabled();
        p->setWorkingDirectory(dir);
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("GIT_TERMINAL_PROMPT", "0");
        env.insert("GIT_MERGE_AUTOEDIT", "no");
        p->setProcessEnvironment(env);

        auto result = std::make_shared<GitResult>();
        result->started = true;

        connect(p, &QProcess::readyReadStandardOutput, this, [this, p, result]() {
            const QByteArray b = p->readAllStandardOutput();
            result->stdOut += QString::fromUtf8(b);
            appendProcessText(b, true);
        });
        connect(p, &QProcess::readyReadStandardError, this, [this, p, result]() {
            const QByteArray b = p->readAllStandardError();
            result->stdErr += QString::fromUtf8(b);
            appendProcessText(b, true);
        });
        connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError err) {
            if (err != QProcess::FailedToStart) return;
            outputConsole->appendPlainText("[錯誤] 找不到 git，請確認已安裝 Git 並加入 PATH。");
            gitProc = nullptr;
            p->deleteLater();
            updateStopEnabled();
        });
        connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, p, result, title, onDone](int code, QProcess::ExitStatus status) {
            const QByteArray o = p->readAllStandardOutput();
            const QByteArray e = p->readAllStandardError();
            result->stdOut += QString::fromUtf8(o);
            result->stdErr += QString::fromUtf8(e);
            appendProcessText(o, true);
            appendProcessText(e, true);
            result->exitCode = (status == QProcess::CrashExit) ? -1 : code;
            gitProc = nullptr;
            p->deleteLater();
            updateStopEnabled();

            if (status == QProcess::CrashExit) {
                outputConsole->appendPlainText(stopRequested ? "[已停止] " + title : "[異常結束] " + title);
            } else if (code == 0) {
                outputConsole->appendPlainText("[完成] " + title);
            } else {
                outputConsole->appendPlainText("[失敗] " + title + "（結束代碼 " + QString::number(code) + "）");
                if (result->stdErr.contains("terminal prompts disabled") || result->stdErr.contains("could not read Username")
                    || result->stdErr.contains("Authentication failed")) {
                    outputConsole->appendPlainText("[提示] 尚未登入 GitHub。請安裝 Git Credential Manager（Git for Windows 預設內建），"
                                                   "或先在命令列執行一次 git push 完成登入；密碼請使用 Personal Access Token。");
                }
            }
            if (onDone) onDone(*result);
        });

        p->start("git", QStringList{"-c", "core.quotepath=false"} + args);
    }

    void showGitLog()
    {
        if (repoDir.isEmpty()) return;
        GitResult r = execGit({"log", "--oneline", "--decorate", "-n", "15"});
        outputConsole->appendPlainText("=== 最近 15 筆提交紀錄 ===");
        if (!r.stdOut.trimmed().isEmpty()) {
            outputConsole->appendPlainText(r.stdOut.trimmed());
        } else {
            outputConsole->appendPlainText("(尚無提交紀錄)");
        }
    }

    void refreshGitState()
    {
        statusList->clear();
        branchCombo->clear();
        editor->setGitChangedLines({}, {});
        gitRoot.clear();

        if (repoDir.isEmpty()) return;

        GitResult checkRepo = execGit({"rev-parse", "--is-inside-work-tree"});
        if (!checkRepo.started) {
            statusList->addItem("[未偵測到 git，請確認已安裝 Git 並加入 PATH]");
            return;
        }
        if (checkRepo.exitCode != 0) {
            statusList->addItem("[此資料夾尚未初始化 Git，請點上方「初始化 Git」]");
            return;
        }
        GitResult rootRes = execGit({"rev-parse", "--show-toplevel"});
        gitRoot = (rootRes.exitCode == 0) ? rootRes.stdOut.trimmed() : repoDir;

        // 讀取遠端 origin 網址（使用者正在輸入時不要覆蓋）
        GitResult remoteRes = execGit({"remote", "get-url", "origin"});
        if (remoteRes.exitCode == 0 && !remoteUrlInput->hasFocus()) {
            remoteUrlInput->setText(remoteRes.stdOut.trimmed());
        }

        // 讀取分支清單
        GitResult branchRes = execGit({"branch", "--list"});
        if (branchRes.exitCode == 0) {
            const QStringList lines = branchRes.stdOut.split('\n', Qt::SkipEmptyParts);
            int activeIdx = 0;
            for (const QString &line : lines) {
                bool isCurrent = line.startsWith('*');
                QString bName = line.mid(2).trimmed();
                if (bName.isEmpty() || bName.startsWith('(')) continue;   // 略過 (HEAD detached ...)
                if (isCurrent) activeIdx = branchCombo->count();
                branchCombo->addItem(bName);
            }
            if (branchCombo->count() > 0) {
                branchCombo->setCurrentIndex(activeIdx);
            }
        }

        // 讀取變更檔案狀態
        GitResult statusRes = execGit({"status", "--porcelain"});
        if (statusRes.exitCode == 0) {
            const QStringList lines = statusRes.stdOut.split('\n', Qt::SkipEmptyParts);
            if (lines.isEmpty()) {
                QListWidgetItem *cleanItem = new QListWidgetItem("✓ 工作目錄乾淨，無未提交變更");
                cleanItem->setForeground(QColor("#3FB950"));
                statusList->addItem(cleanItem);
            } else {
                for (const QString &line : lines) {
                    if (line.length() < 4) continue;
                    QString code = line.left(2).trimmed();
                    QString relPath = line.mid(3);
                    const int arrow = relPath.indexOf(" -> ");          // 更名：舊名 -> 新名
                    if (arrow >= 0) relPath = relPath.mid(arrow + 4);
                    relPath = relPath.trimmed();
                    if (relPath.size() >= 2 && relPath.startsWith('"') && relPath.endsWith('"')) {
                        relPath = relPath.mid(1, relPath.size() - 2);
                    }
                    const bool isNew = (code == "??") || code.contains('A');
                    QString badge = isNew ? "[新增]" :
                                    code.contains('M') ? "[修改]" :
                                    code.contains('D') ? "[刪除]" :
                                    code.contains('R') ? "[更名]" : "[" + code + "]";
                    QListWidgetItem *item = new QListWidgetItem(badge + " " + relPath);
                    item->setData(Qt::UserRole, relPath);
                    item->setForeground(isNew ? QColor("#3FB950") : code.contains('D') ? QColor("#F85149") : QColor("#D29922"));
                    statusList->addItem(item);
                }
            }
        }

        updateEditorGitGutter();
    }

    void updateEditorGitGutter()
    {
        if (repoDir.isEmpty() || activePath.isEmpty() || gitRoot.isEmpty()) {
            editor->setGitChangedLines({}, {});
            return;
        }

        // 以 git 根目錄判斷檔案是否在儲存庫內（開啟的資料夾可能只是儲存庫的子資料夾）
        if (!isSameOrInside(activePath, gitRoot)) {
            editor->setGitChangedLines({}, {});
            return;
        }
        const QString relPath = QDir::cleanPath(activePath);     // git 接受工作樹內的絕對路徑

        QSet<int> added;
        QSet<int> modified;

        // 尚未被 git 追蹤（且沒被 .gitignore 排除）的新檔案：整份標成「新增」
        GitResult untracked = execGit({"ls-files", "--others", "--exclude-standard", "--", relPath});
        if (untracked.exitCode == 0 && !untracked.stdOut.trimmed().isEmpty()) {
            for (int i = 1; i <= editor->blockCount(); ++i) added.insert(i);
            editor->setGitChangedLines(added, modified);
            return;
        }

        GitResult diffRes = execGit({"diff", "-U0", "--", relPath});
        if (diffRes.exitCode != 0) {
            editor->setGitChangedLines({}, {});
            return;
        }

        static const QRegularExpression hunkRe(R"(^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@)");
        const QStringList lines = diffRes.stdOut.split('\n');
        for (const QString &line : lines) {
            QRegularExpressionMatch m = hunkRe.match(line);
            if (m.hasMatch()) {
                int oldCount = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
                int newStart = m.captured(3).toInt();
                int newCount = m.captured(4).isEmpty() ? 1 : m.captured(4).toInt();
                for (int i = 0; i < newCount; ++i) {
                    if (oldCount == 0) {
                        added.insert(newStart + i);
                    } else {
                        modified.insert(newStart + i);
                    }
                }
            }
        }
        editor->setGitChangedLines(added, modified);
    }

    void logGitResult(const QString &title, const GitResult &r)
    {
        outputConsole->appendPlainText("=== " + title + " ===");
        if (!r.stdOut.trimmed().isEmpty()) outputConsole->appendPlainText(r.stdOut.trimmed());
        if (!r.stdErr.trimmed().isEmpty()) outputConsole->appendPlainText(r.stdErr.trimmed());
    }

    void setLanguageByExtension(const QString &filePath)
    {
        QString ext = QFileInfo(filePath).suffix().toLower();
        CodeLanguage target = CodeLanguage::PlainText;
        if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "hpp" || ext == "h") {
            target = CodeLanguage::Cpp;
        } else if (ext == "c") {
            target = CodeLanguage::C;
        } else if (ext == "py") {
            target = CodeLanguage::Python;
        } else if (ext == "java") {
            target = CodeLanguage::Java;
        }

        int idx = langCombo->findData(static_cast<int>(target));
        if (idx >= 0) {
            langCombo->setCurrentIndex(idx);
        }
    }

    void loadFileIntoEditor(const QString &path, bool skipConfirm = false)
    {
        if (!skipConfirm && path != activePath && !confirmSaveChanges()) return;

        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QMessageBox::warning(this, "錯誤", "無法開啟檔案：" + f.errorString());
            return;
        }
        const QByteArray data = f.readAll();
        f.close();

        if (data.left(8000).contains('\0')) {
            QMessageBox::warning(this, "無法開啟", "這看起來是二進位檔案，無法在文字編輯器中開啟。");
            return;
        }

        // 一律以 UTF-8 讀取（Qt5 的 QTextStream 預設是系統地區編碼，會讓中文變亂碼）
        QString text = QString::fromUtf8(data);
        if (text.contains(QChar::ReplacementCharacter)) {
            text = QString::fromLocal8Bit(data);
            outputConsole->appendPlainText("[注意] " + QFileInfo(path).fileName()
                                           + " 不是 UTF-8 編碼，已改用系統編碼讀取，儲存時會轉成 UTF-8。");
        }
        if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);

        const bool sameFile = (path == activePath);
        const int oldPos = editor->textCursor().position();
        const int oldScroll = editor->verticalScrollBar()->value();

        editor->setPlainText(text);
        editor->document()->setModified(false);
        activePath = path;
        setLanguageByExtension(path);

        if (sameFile) {                              // 重新載入同一個檔案：保留游標與捲動位置
            QTextCursor c = editor->textCursor();
            c.setPosition(qMin(oldPos, editor->document()->characterCount() - 1));
            editor->setTextCursor(c);
            editor->verticalScrollBar()->setValue(oldScroll);
        }

        if (repoDir.isEmpty()) {
            setRepositoryFolder(QFileInfo(path).absolutePath());
        } else {
            updateEditorGitGutter();
        }
        selectInWorkspace(path);
        setWindowTitle("NewCodeEditor - " + activePath + " [*]");
    }

    // 重新載入磁碟上的版本（pull / 切換分支之後使用）；有未儲存修改時不會覆蓋
    void reloadActiveFile()
    {
        if (activePath.isEmpty() || !QFileInfo::exists(activePath)) return;
        if (editor->document()->isModified()) {
            outputConsole->appendPlainText("[注意] 目前檔案有未儲存的修改，未自動重新載入磁碟上的版本。");
            return;
        }
        loadFileIntoEditor(activePath, true);
    }

    void newFile()
    {
        if (!confirmSaveChanges()) return;
        editor->clear();
        editor->document()->setModified(false);
        activePath.clear();
        editor->setGitChangedLines({}, {});
        setWindowTitle("NewCodeEditor - 未命名 [*]");
    }

    void openFile()
    {
        QString startDir = repoDir.isEmpty() ? QString() : repoDir;
        QString path = QFileDialog::getOpenFileName(
            this, "開啟檔案", startDir,
            "所有支援檔案 (*.cpp *.h *.c *.py *.java *.txt);;C++ (*.cpp *.h);;C (*.c);;Python (*.py);;Java (*.java);;所有檔案 (*.*)");
        if (path.isEmpty()) {
            return;
        }
        loadFileIntoEditor(path);
    }

    bool saveFile()
    {
        if (activePath.isEmpty()) {
            return saveFileAs();
        }
        if (!writeFile(activePath)) {
            return false;
        }
        refreshGitState();
        return true;
    }

    bool saveFileAs()
    {
        QString startDir = !activePath.isEmpty() ? QFileInfo(activePath).absolutePath() : repoDir;
        QString filter = "C++ 檔案 (*.cpp);;C 檔案 (*.c);;Python 檔案 (*.py);;Java 檔案 (*.java);;純文字 (*.txt);;所有檔案 (*.*)";
        QString selectedFilter;
        QString path = QFileDialog::getSaveFileName(this, "另存新檔", startDir, filter, &selectedFilter);
        if (path.isEmpty()) {
            return false;
        }

        // 使用者沒打副檔名時，依所選的檔案類型補上，才能正確判斷語言與編譯
        if (QFileInfo(path).suffix().isEmpty()) {
            QString ext;
            if (selectedFilter.contains("*.cpp")) ext = ".cpp";
            else if (selectedFilter.contains("*.c)")) ext = ".c";
            else if (selectedFilter.contains("*.py")) ext = ".py";
            else if (selectedFilter.contains("*.java")) ext = ".java";
            else if (selectedFilter.contains("*.txt")) ext = ".txt";
            if (!ext.isEmpty()) {
                path += ext;
                if (QFileInfo::exists(path)
                    && QMessageBox::question(this, "覆蓋檔案", QFileInfo(path).fileName() + " 已存在，要覆蓋嗎？") != QMessageBox::Yes) {
                    return false;
                }
            }
        }

        if (!writeFile(path)) {                      // 寫入成功才更新目前檔案路徑
            return false;
        }
        activePath = path;
        setLanguageByExtension(path);
        setWindowTitle("NewCodeEditor - " + activePath + " [*]");
        if (repoDir.isEmpty()) {
            setRepositoryFolder(QFileInfo(path).absolutePath());
        } else {
            refreshGitState();
        }
        return true;
    }

    bool writeFile(const QString &path)
    {
        // QSaveFile：先寫到暫存檔，成功才取代原檔，寫到一半失敗不會毀掉原本的檔案
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QMessageBox::warning(this, "錯誤", "無法寫入檔案：" + f.errorString());
            return false;
        }
        f.write(editor->toPlainText().toUtf8());
        if (!f.commit()) {
            QMessageBox::warning(this, "錯誤", "儲存失敗：" + f.errorString());
            return false;
        }
        editor->document()->setModified(false);
        return true;
    }

    void buildAndRun(bool shouldRun)
    {
        if (buildProc || runProc) {
            outputConsole->appendPlainText("[提示] 上一個編譯或執行尚未結束，請先按「停止」(Shift+F5)。");
            return;
        }
        if (!saveFile()) {
            return;
        }

        outputConsole->clear();
        stopRequested = false;
        QFileInfo info(activePath);
        QString dirPath = info.absolutePath();
        QString fileName = info.fileName();
        QString baseName = info.completeBaseName();
        auto lang = static_cast<CodeLanguage>(langCombo->currentData().toInt());

        if (lang == CodeLanguage::PlainText) {
            outputConsole->appendPlainText("[提示] 純文字檔案不需編譯。");
            return;
        }

#ifdef Q_OS_WIN
        const QString pythonCmd = "python";
#else
        const QString pythonCmd = "python3";
#endif

        QString compileCmd;
        QStringList compileArgs;
        QString runCmd;
        QStringList runArgs;

        if (lang == CodeLanguage::Cpp) {
            QString exeName = baseName + ".exe";
            compileCmd = "g++";
            compileArgs << "-x" << "c++" << "-std=c++17" << "-Wall" << fileName << "-o" << exeName;   // -x：沒有副檔名也能編譯
            runCmd = dirPath + "/" + exeName;
        } else if (lang == CodeLanguage::C) {
            QString exeName = baseName + ".exe";
            compileCmd = "gcc";
            compileArgs << "-x" << "c" << "-Wall" << fileName << "-o" << exeName;
            runCmd = dirPath + "/" + exeName;
        } else if (lang == CodeLanguage::Java) {
            if (info.suffix().toLower() != "java") {
                outputConsole->appendPlainText("[錯誤] Java 原始檔的副檔名必須是 .java，請用「另存新檔」改名（檔名要與 public class 相同）。");
                return;
            }
            compileCmd = "javac";
            compileArgs << fileName;
            runCmd = "java";
            runArgs << baseName;
        } else if (lang == CodeLanguage::Python) {
            if (!shouldRun) {
                compileCmd = pythonCmd;
                compileArgs << "-m" << "py_compile" << fileName;
            } else {
                runCmd = pythonCmd;
                runArgs << fileName;
            }
        }

        auto startRun = [this, shouldRun, runCmd, runArgs, dirPath]() {
            if (shouldRun && !runCmd.isEmpty()) {
                runStage(runCmd, runArgs, dirPath, false, nullptr);
            }
        };

        if (!compileCmd.isEmpty()) {
            runStage(compileCmd, compileArgs, dirPath, true, startRun);
        } else {
            startRun();
        }
    }

    // 以非同步方式執行一個階段（編譯或執行），輸出即時顯示，介面不會被卡住
    void runStage(const QString &cmd, const QStringList &args, const QString &dir,
                  bool isCompile, std::function<void()> onSuccess)
    {
        outputConsole->appendPlainText((isCompile ? "> " : "> 執行: ") + cmd + " " + args.join(' '));
        outputConsole->appendPlainText(QString());      // 讓後續輸出從新的一行開始

        QProcess *proc = new QProcess(this);
        QElapsedTimer *timer = new QElapsedTimer();
        timer->start();
        proc->setWorkingDirectory(dir);
        proc->setInputChannelMode(QProcess::ManagedInputChannel);
        (isCompile ? buildProc : runProc) = proc;
        if (!isCompile) setStdinEnabled(false);
        updateStopEnabled();

        connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
            appendProcessText(proc->readAllStandardOutput());
        });
        connect(proc, &QProcess::readyReadStandardError, this, [this, proc]() {
            appendProcessText(proc->readAllStandardError());
        });
        connect(proc, &QProcess::errorOccurred, this, [this, proc, cmd, isCompile](QProcess::ProcessError err) {
            if (err != QProcess::FailedToStart) return;
            outputConsole->appendPlainText(isCompile
                ? "[錯誤] 找不到編譯器: " + cmd + "（請確認已加入系統 PATH）"
                : "[錯誤] 無法啟動執行檔或直譯器: " + cmd);
            (isCompile ? buildProc : runProc) = nullptr;
            if (!isCompile) setStdinEnabled(false);
            proc->deleteLater();
            updateStopEnabled();
        });
        if (!isCompile) {
            connect(proc, &QProcess::started, this, [this, proc]() {
                if (runProc != proc) return;
                setStdinEnabled(true);
                stdinInput->setFocus();
                outputConsole->appendPlainText("[就緒] 程式已啟動，現在可以送出輸入。");
            });
        }
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc, isCompile, onSuccess, timer](int code, QProcess::ExitStatus status) {
            appendProcessText(proc->readAllStandardOutput());
            appendProcessText(proc->readAllStandardError());
            (isCompile ? buildProc : runProc) = nullptr;
            if (!isCompile) setStdinEnabled(false);
            proc->deleteLater();
            updateStopEnabled();

            if (status == QProcess::CrashExit) {
                outputConsole->appendPlainText(stopRequested ? "[已停止]" : "[程式異常結束]");
            } else if (isCompile) {
                if (code != 0) {
                    outputConsole->appendPlainText("[編譯失敗] 結束代碼: " + QString::number(code));
                } else {
                    outputConsole->appendPlainText("[編譯成功]");
                    if (onSuccess) onSuccess();
                }
            } else {
                outputConsole->appendPlainText("[程式結束] 結束代碼: " + QString::number(code)
                    + "，執行時間: " + QString::number(timer->elapsed() / 1000.0, 'f', 2) + " 秒");
            }
            delete timer;
        });

        proc->start(cmd, args);
    }

    void setStdinEnabled(bool on)
    {
        // 保持輸入列可編輯；僅在子程序已啟動時允許送出。
        if (stdinInput) stdinInput->setEnabled(true);
        if (stdinSendBtn) stdinSendBtn->setEnabled(on);
        if (stdinEofBtn) stdinEofBtn->setEnabled(on);
    }

    void sendStdinLine()
    {
        if (!runProc || runProc->state() != QProcess::Running) {
            outputConsole->appendPlainText(runProc && runProc->state() == QProcess::Starting
                ? "[尚未就緒] 程式仍在啟動，輸入內容已保留；啟動完成後再按 Enter 送出。"
                : "[輸入未送出] 目前沒有正在執行且可接收輸入的程式；輸入內容已保留。");
            return;
        }

        const QByteArray input = (stdinInput->text() + QLatin1Char('\n')).toUtf8();
        const qint64 bytesQueued = runProc->write(input);
        if (bytesQueued != input.size()) {
            const QString detail = bytesQueued < 0
                ? runProc->errorString()
                : QString("僅排入 %1/%2 bytes，部分內容可能已送達")
                      .arg(bytesQueued).arg(input.size());
            outputConsole->appendPlainText("[輸入未完整送出] " + detail
                + "；原內容仍保留，請先確認程式狀態再決定是否重送。");
            return;
        }

        stdinInput->clear();
        appendProcessText(input, true);
    }

    void toggleComment()
    {
        auto lang = static_cast<CodeLanguage>(langCombo->currentData().toInt());
        const QString marker = (lang == CodeLanguage::Python) ? "#" : "//";
        QTextCursor c = editor->textCursor();
        c.beginEditBlock();
        int start = c.hasSelection() ? qMin(c.anchor(), c.position()) : c.position();
        int end = c.hasSelection() ? qMax(c.anchor(), c.position()) : c.position();
        c.setPosition(start);
        int firstBlock = c.blockNumber();
        c.setPosition(end);
        int lastBlock = c.blockNumber();
        if (c.positionInBlock() == 0 && lastBlock > firstBlock) --lastBlock;
        for (int b = firstBlock; b <= lastBlock; ++b) {
            QTextBlock block = editor->document()->findBlockByNumber(b);
            QString text = block.text();
            QString trimmed = text.trimmed();
            QTextCursor bc(block);
            if (trimmed.startsWith(marker)) {
                int idx = text.indexOf(marker);
                bc.setPosition(block.position() + idx);
                bc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, marker.length());
                if (text.mid(idx + marker.length(), 1) == " ")
                    bc.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, 1);
                bc.removeSelectedText();
            } else if (!trimmed.isEmpty()) {
                int indent = 0;
                while (indent < text.length() && text[indent].isSpace()) ++indent;
                bc.setPosition(block.position() + indent);
                bc.insertText(marker + " ");
            }
        }
        c.endEditBlock();
    }

    void duplicateLine()
    {
        QTextCursor c = editor->textCursor();
        QString line = c.block().text();
        c.beginEditBlock();
        c.movePosition(QTextCursor::EndOfBlock);
        c.insertText("\n" + line);
        c.endEditBlock();
        editor->setTextCursor(c);
    }

    void adjustEditorFont(int delta)
    {
        QFont f = editor->font();
        int size = qBound(8, f.pointSize() + delta, 28);
        f.setPointSize(size);
        editor->setFont(f);
        outputConsole->setFont(f);
        if (stdinInput) stdinInput->setFont(f);
    }

    void appendProcessText(const QByteArray &bytes, bool utf8 = false)
    {
        if (bytes.isEmpty()) return;
        QTextCursor c = outputConsole->textCursor();
        c.movePosition(QTextCursor::End);
        QString text;
        if (utf8) {
            text = QString::fromUtf8(bytes);
        } else {
            text = QString::fromUtf8(bytes);
            if (text.contains(QChar(0xFFFD))) {
                QString local = QString::fromLocal8Bit(bytes);
                if (!local.contains(QChar(0xFFFD))) text = local;
            }
        }
        c.insertText(text);
        outputConsole->setTextCursor(c);
        outputConsole->ensureCursorVisible();
    }

    void updateStopEnabled()
    {
        if (stopBtn) stopBtn->setEnabled(buildProc || runProc || gitProc);
    }

    void stopProcesses()
    {
        stopRequested = true;
        if (buildProc) buildProc->kill();
        if (runProc) runProc->kill();
        if (gitProc) gitProc->kill();
    }

    void findNext()
    {
        QString target = findInput->text();
        if (target.isEmpty()) {
            return;
        }
        if (!editor->find(target)) {
            QTextCursor c = editor->textCursor();
            c.movePosition(QTextCursor::Start);
            editor->setTextCursor(c);
            editor->find(target);
        }
    }

    void replaceCurrent()
    {
        QString target = findInput->text();
        if (target.isEmpty()) {
            return;
        }
        QTextCursor c = editor->textCursor();
        if (c.hasSelection() && c.selectedText() == target) {
            c.insertText(replaceInput->text());
        }
        findNext();
    }

    void refreshStatus()
    {
        QTextCursor c = editor->textCursor();
        statusBar()->showMessage(QString("語言: %1  |  行 %2，欄 %3")
                                     .arg(langCombo->currentText())
                                     .arg(c.blockNumber() + 1)
                                     .arg(c.positionInBlock() + 1));
    }

    EditorWidget *editor;
    NewHighlighter *highlighter;
    QPlainTextEdit *outputConsole;
    QLineEdit *stdinInput = nullptr;
    QPushButton *stdinSendBtn = nullptr;
    QPushButton *stdinEofBtn = nullptr;
    QComboBox *langCombo;
    QToolBar *findBar;
    QLineEdit *findInput;
    QLineEdit *replaceInput;

    QLabel *repoPathLabel;
    QLabel *workspacePathLabel = nullptr;
    QFileSystemModel *workspaceModel = nullptr;
    QTreeView *workspaceTree = nullptr;
    QLineEdit *remoteUrlInput;
    QComboBox *branchCombo;
    QListWidget *statusList;
    QLineEdit *commitMsgInput;

    QString activePath;
    QString repoDir;
    QString gitRoot;                 // git 儲存庫根目錄（git status 的路徑是相對於它）

    QPushButton *stopBtn = nullptr;
    QProcess *buildProc = nullptr;
    QProcess *runProc = nullptr;
    QProcess *gitProc = nullptr;
    bool stopRequested = false;
};

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    NewMainWindow win;
    win.show();
    return app.exec();
}

#include "main.moc"
