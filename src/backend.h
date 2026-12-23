#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <vector>

struct TierData {
    QString text;
    int words = 0;
    int tokens = 0;
    QString method;
    bool valid = false;
};

enum class Tier : int {
    Title = 0,
    Gist = 1,
    Summary = 2,
    Full = 3
};

struct SemanticNode {
    QString id;
    QString nodeType;
    int depth = 0;
    QString title;
    int chapterNumber = -1;
    TierData tiers[4]; // indexed by Tier
    int subtreeWords = 0;
    int subtreeTokens = 0;
    double salience = 0.5;
    double redundancy = 0.1;
    QString discourseRole;
    bool droppable = true;
    QString pageStart;
    QString pageEnd;
    QStringList themes;
    QStringList entities;
    int parent = -1;
    std::vector<int> children;

    // Canonical full-book word span [wordStart, wordEnd) for location-preserving zoom.
    int wordStart = 0;
    int wordEnd = 0;
    int chapterIdx = -1;
    int partIdx = -1;
};

struct FrontierEntry {
    int nodeIdx = 0;
    Tier tier = Tier::Title;
    bool showChapterHeader = false;
    QString chapterHeaderTitle;
    bool canExpand = false;
    bool canCollapse = false;
    bool locallyPinned = false;
};

class PassageModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        NodeIdRole = Qt::UserRole + 1,
        NodeTypeRole,
        DepthRole,
        TitleRole,
        TierNameRole,
        TextRole,
        WordsRole,
        PageLabelRole,
        WordStartRole,
        WordEndRole,
        ShowChapterHeaderRole,
        ChapterHeaderTitleRole,
        CanExpandRole,
        CanCollapseRole,
        LocallyPinnedRole,
        IsAnchorRole
    };

    explicit PassageModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setEntries(const std::vector<SemanticNode> *nodes,
                    std::vector<FrontierEntry> entries,
                    int anchorRow);
    void setAnchorRow(int anchorRow);
    int anchorRow() const { return m_anchorRow; }
    const std::vector<FrontierEntry> &entries() const { return m_entries; }

private:
    const std::vector<SemanticNode> *m_nodes = nullptr;
    std::vector<FrontierEntry> m_entries;
    int m_anchorRow = 0;
};

class Backend : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool loaded READ loaded NOTIFY bookChanged)
    Q_PROPERTY(QString bookTitle READ bookTitle NOTIFY bookChanged)
    Q_PROPERTY(QString bookAuthor READ bookAuthor NOTIFY bookChanged)
    Q_PROPERTY(QString filePath READ filePath NOTIFY bookChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorChanged)

    Q_PROPERTY(int totalWords READ totalWords NOTIFY bookChanged)
    Q_PROPERTY(int minWords READ minWords NOTIFY bookChanged)
    Q_PROPERTY(int targetWords READ targetWords WRITE setTargetWords NOTIFY squishChanged)
    Q_PROPERTY(int renderedWords READ renderedWords NOTIFY squishChanged)
    Q_PROPERTY(double lengthSlider READ lengthSlider WRITE setLengthSlider NOTIFY squishChanged)
    Q_PROPERTY(int readingMinutes READ readingMinutes NOTIFY squishChanged)
    Q_PROPERTY(int passageCount READ passageCount NOTIFY squishChanged)
    Q_PROPERTY(bool hasLocalOverrides READ hasLocalOverrides NOTIFY squishChanged)

    Q_PROPERTY(int anchorWord READ anchorWord NOTIFY locationChanged)
    Q_PROPERTY(int anchorRow READ anchorRow NOTIFY locationChanged)
    Q_PROPERTY(double progressPercent READ progressPercent NOTIFY locationChanged)
    Q_PROPERTY(QString currentChapterTitle READ currentChapterTitle NOTIFY locationChanged)
    Q_PROPERTY(int currentChapterIdx READ currentChapterIdx NOTIFY locationChanged)
    Q_PROPERTY(QString currentPage READ currentPage NOTIFY locationChanged)
    Q_PROPERTY(QString focusQuery READ focusQuery WRITE setFocusQuery NOTIFY squishChanged)

    Q_PROPERTY(PassageModel *passages READ passages CONSTANT)
    Q_PROPERTY(QVariantList toc READ toc NOTIFY bookChanged)

public:
    explicit Backend(QObject *parent = nullptr);

    bool loaded() const { return !m_nodes.empty(); }
    QString bookTitle() const { return m_bookTitle; }
    QString bookAuthor() const { return m_bookAuthor; }
    QString filePath() const { return m_filePath; }
    QString errorMessage() const { return m_errorMessage; }

    int totalWords() const { return m_totalWords; }
    int minWords() const { return m_minWords; }
    int targetWords() const { return m_targetWords; }
    int renderedWords() const { return m_renderedWords; }
    double lengthSlider() const;
    int readingMinutes() const;
    int passageCount() const { return static_cast<int>(m_passages.entries().size()); }
    bool hasLocalOverrides() const { return !m_expandedNodes.isEmpty() || !m_collapsedNodes.isEmpty(); }

    int anchorWord() const { return m_anchorWord; }
    int anchorRow() const { return m_passages.anchorRow(); }
    double progressPercent() const;
    QString currentChapterTitle() const { return m_currentChapterTitle; }
    int currentChapterIdx() const { return m_currentChapterIdx; }
    QString currentPage() const { return m_currentPage; }
    QString focusQuery() const { return m_focusQuery; }

    PassageModel *passages() { return &m_passages; }
    QVariantList toc() const { return m_toc; }

    Q_INVOKABLE bool loadFile(const QString &path);
    Q_INVOKABLE bool loadDefaultIfAvailable();
    Q_INVOKABLE void openFileDialog();

    Q_INVOKABLE void setTargetWords(int words);
    Q_INVOKABLE void setLengthSlider(double position);
    Q_INVOKABLE void stepLength(double factor);
    Q_INVOKABLE void setPreset(int presetIndex);
    Q_INVOKABLE void setFocusQuery(const QString &query);

    // Track current reading location in canonical book words as the reader scrolls.
    Q_INVOKABLE void updateAnchorFromRow(int row, double fractionWithinRow = 0.0);
    Q_INVOKABLE void jumpToWord(int wordOffset);

    // Local expand/collapse of a single passage in place while keeping location anchored.
    Q_INVOKABLE void toggleExpandRow(int row);
    Q_INVOKABLE void collapseRow(int row);
    Q_INVOKABLE void resetOverrides();

signals:
    void bookChanged();
    void squishChanged();
    void locationChanged();
    void errorChanged();
    void anchorRestored(int row, double fraction);

private slots:
    void handlePortalResponse(uint response, const QVariantMap &results);

private:
    int parseNode(const QJsonObject &obj, int parentIdx, int chapterIdx, int partIdx, int &wordCursor);
    void buildToc();
    void recomputeFrontier(bool restoreViewport);
    int findBestRowForWord(const std::vector<FrontierEntry> &entries, int wordOffset) const;
    void updateLocationMetaFromRow(int row);
    static QString tierName(Tier tier);
    static std::vector<Tier> availableTiers(const SemanticNode &node);
    double nodePriority(const SemanticNode &node, int deltaCost, const QStringList &focusTerms) const;

    std::vector<SemanticNode> m_nodes;
    QHash<QString, int> m_idToIndex;
    PassageModel m_passages;
    QVariantList m_toc;

    QString m_bookTitle;
    QString m_bookAuthor;
    QString m_filePath;
    QString m_errorMessage;

    int m_totalWords = 0;
    int m_minWords = 100;
    int m_targetWords = 2500;
    int m_renderedWords = 0;

    int m_anchorWord = 0;
    int m_currentChapterIdx = -1;
    QString m_currentChapterTitle;
    QString m_currentPage;
    QString m_focusQuery;

    QSet<int> m_expandedNodes;
    QSet<int> m_collapsedNodes;
};
