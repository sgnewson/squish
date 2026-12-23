#include "backend.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace {

constexpr int kDefaultTargetWords = 2500;
constexpr int kMinSliderWords = 100;

struct WorkingItem {
    int nodeIdx = 0;
    Tier tier = Tier::Title;
    bool locallyPinned = false;
};

} // namespace

PassageModel::PassageModel(QObject *parent) : QAbstractListModel(parent) {}

int PassageModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

QVariant PassageModel::data(const QModelIndex &index, int role) const {
    if (!m_nodes || !index.isValid() || index.row() < 0
        || index.row() >= static_cast<int>(m_entries.size()))
        return {};

    const FrontierEntry &entry = m_entries[static_cast<size_t>(index.row())];
    const SemanticNode &node = (*m_nodes)[static_cast<size_t>(entry.nodeIdx)];
    const TierData &td = node.tiers[static_cast<int>(entry.tier)];

    switch (role) {
    case NodeIdRole:
        return node.id;
    case NodeTypeRole:
        return node.nodeType;
    case DepthRole:
        return node.depth;
    case TitleRole:
        return node.title;
    case TierNameRole: {
        switch (entry.tier) {
        case Tier::Title: return QStringLiteral("title");
        case Tier::Gist: return QStringLiteral("gist");
        case Tier::Summary: return QStringLiteral("summary");
        case Tier::Full: return QStringLiteral("full");
        }
        return QStringLiteral("gist");
    }
    case TextRole:
        return td.text;
    case WordsRole:
        return td.words;
    case PageLabelRole: {
        auto cleanPage = [](QString p) {
            p.remove(QStringLiteral("[Pg "));
            p.remove(QStringLiteral("]"));
            p.remove(QStringLiteral("["));
            return p.trimmed();
        };
        const QString ps = cleanPage(node.pageStart);
        const QString pe = cleanPage(node.pageEnd);
        if (!ps.isEmpty() && !pe.isEmpty() && ps != pe)
            return QStringLiteral("p. %1–%2").arg(ps, pe);
        if (!ps.isEmpty())
            return QStringLiteral("p. %1").arg(ps);
        return QString();
    }
    case WordStartRole:
        return node.wordStart;
    case WordEndRole:
        return node.wordEnd;
    case ShowChapterHeaderRole:
        return entry.showChapterHeader;
    case ChapterHeaderTitleRole:
        return entry.chapterHeaderTitle;
    case CanExpandRole:
        return entry.canExpand;
    case CanCollapseRole:
        return entry.canCollapse;
    case LocallyPinnedRole:
        return entry.locallyPinned;
    case IsAnchorRole:
        return index.row() == m_anchorRow;
    }
    return {};
}

QHash<int, QByteArray> PassageModel::roleNames() const {
    return {
        {NodeIdRole, "nodeId"},
        {NodeTypeRole, "nodeType"},
        {DepthRole, "depth"},
        {TitleRole, "title"},
        {TierNameRole, "tierName"},
        {TextRole, "text"},
        {WordsRole, "words"},
        {PageLabelRole, "pageLabel"},
        {WordStartRole, "wordStart"},
        {WordEndRole, "wordEnd"},
        {ShowChapterHeaderRole, "showChapterHeader"},
        {ChapterHeaderTitleRole, "chapterHeaderTitle"},
        {CanExpandRole, "canExpand"},
        {CanCollapseRole, "canCollapse"},
        {LocallyPinnedRole, "locallyPinned"},
        {IsAnchorRole, "isAnchor"},
    };
}

void PassageModel::setEntries(const std::vector<SemanticNode> *nodes,
                              std::vector<FrontierEntry> entries,
                              int anchorRow) {
    beginResetModel();
    m_nodes = nodes;
    m_entries = std::move(entries);
    m_anchorRow = anchorRow;
    endResetModel();
}

void PassageModel::setAnchorRow(int anchorRow) {
    if (anchorRow == m_anchorRow)
        return;
    const int oldRow = m_anchorRow;
    m_anchorRow = anchorRow;
    if (oldRow >= 0 && oldRow < static_cast<int>(m_entries.size()))
        emit dataChanged(index(oldRow), index(oldRow), {IsAnchorRole});
    if (m_anchorRow >= 0 && m_anchorRow < static_cast<int>(m_entries.size()))
        emit dataChanged(index(m_anchorRow), index(m_anchorRow), {IsAnchorRole});
}

Backend::Backend(QObject *parent) : QObject(parent), m_passages(this) {}

double Backend::lengthSlider() const {
    if (m_totalWords <= m_minWords)
        return 1.0;
    const double lo = std::log(static_cast<double>(std::max(1, m_minWords)));
    const double hi = std::log(static_cast<double>(m_totalWords));
    const double cur = std::log(static_cast<double>(std::clamp(m_targetWords, m_minWords, m_totalWords)));
    return std::clamp((cur - lo) / (hi - lo), 0.0, 1.0);
}

int Backend::readingMinutes() const {
    return m_renderedWords > 0 ? std::max(1, static_cast<int>(std::round(m_renderedWords / 240.0))) : 0;
}

double Backend::progressPercent() const {
    if (m_totalWords <= 0)
        return 0.0;
    return std::clamp(100.0 * static_cast<double>(m_anchorWord) / static_cast<double>(m_totalWords), 0.0, 100.0);
}

QString Backend::tierName(Tier tier) {
    switch (tier) {
    case Tier::Title: return QStringLiteral("title");
    case Tier::Gist: return QStringLiteral("gist");
    case Tier::Summary: return QStringLiteral("summary");
    case Tier::Full: return QStringLiteral("full");
    }
    return QStringLiteral("gist");
}

std::vector<Tier> Backend::availableTiers(const SemanticNode &node) {
    std::vector<Tier> out;
    for (int i = 0; i < 4; ++i) {
        if (node.tiers[i].valid && node.tiers[i].words > 0)
            out.push_back(static_cast<Tier>(i));
    }
    return out;
}

int Backend::parseNode(const QJsonObject &obj, int parentIdx, int chapterIdx, int partIdx, int &wordCursor) {
    const int idx = static_cast<int>(m_nodes.size());
    m_nodes.emplace_back();

    SemanticNode node;
    node.id = obj.value("id").toString();
    node.nodeType = obj.value("node_type").toString();
    node.depth = obj.value("depth").toInt();
    node.title = obj.value("title").toString();
    node.chapterNumber = obj.value("chapter_number").isNull() ? -1 : obj.value("chapter_number").toInt(-1);
    node.parent = parentIdx;

    const int myChapterIdx = (node.nodeType == "chapter") ? idx : chapterIdx;
    const int myPartIdx = (node.nodeType == "part") ? idx : partIdx;
    node.chapterIdx = myChapterIdx;
    node.partIdx = myPartIdx;

    const QJsonObject reps = obj.value("representations").toObject();
    const char *keys[4] = {"title", "gist", "summary", "full"};
    for (int i = 0; i < 4; ++i) {
        if (reps.contains(keys[i])) {
            const QJsonObject t = reps.value(keys[i]).toObject();
            node.tiers[i].text = t.value("text").toString();
            node.tiers[i].words = t.value("words").toInt();
            node.tiers[i].tokens = t.value("tokens").toInt();
            node.tiers[i].method = t.value("method").toString();
            node.tiers[i].valid = true;
        }
    }

    const QJsonObject budget = obj.value("budget").toObject();
    node.subtreeWords = budget.value("subtree_words").toInt();
    node.subtreeTokens = budget.value("subtree_tokens").toInt();

    const QJsonObject sq = obj.value("squish").toObject();
    node.salience = sq.value("salience").toDouble(0.5);
    node.redundancy = sq.value("redundancy").toDouble(0.1);
    node.discourseRole = sq.value("discourse_role").toString();
    node.droppable = sq.value("droppable").toBool(true);
    for (const QJsonValue &v : sq.value("themes").toArray())
        node.themes << v.toString().toLower();
    for (const QJsonValue &v : sq.value("entities").toArray())
        node.entities << v.toString().toLower();

    const QJsonObject src = obj.value("source").toObject();
    node.pageStart = src.value("page_start").toString();
    node.pageEnd = src.value("page_end").toString();

    node.wordStart = wordCursor;
    m_nodes[static_cast<size_t>(idx)] = std::move(node);
    m_idToIndex.insert(m_nodes[static_cast<size_t>(idx)].id, idx);

    const QJsonArray children = obj.value("children").toArray();
    if (children.isEmpty()) {
        const auto &cur = m_nodes[static_cast<size_t>(idx)];
        const int spanWords = cur.tiers[static_cast<int>(Tier::Full)].valid
            ? cur.tiers[static_cast<int>(Tier::Full)].words
            : cur.subtreeWords;
        wordCursor += std::max(1, spanWords);
        m_nodes[static_cast<size_t>(idx)].wordEnd = wordCursor;
    } else {
        std::vector<int> childIndices;
        childIndices.reserve(static_cast<size_t>(children.size()));
        for (const QJsonValue &childVal : children) {
            const int cIdx = parseNode(childVal.toObject(), idx, myChapterIdx, myPartIdx, wordCursor);
            childIndices.push_back(cIdx);
        }
        m_nodes[static_cast<size_t>(idx)].children = std::move(childIndices);
        m_nodes[static_cast<size_t>(idx)].wordEnd = wordCursor;
    }

    return idx;
}

void Backend::buildToc() {
    m_toc.clear();
    for (size_t i = 0; i < m_nodes.size(); ++i) {
        const SemanticNode &n = m_nodes[i];
        if (n.nodeType == "part" || n.nodeType == "chapter") {
            QVariantMap entry;
            entry.insert("nodeId", n.id);
            entry.insert("title", n.title);
            entry.insert("isPart", n.nodeType == "part");
            entry.insert("wordStart", n.wordStart);
            entry.insert("wordEnd", n.wordEnd);
            entry.insert("chapterIdx", static_cast<int>(i));
            entry.insert("pageStart", n.pageStart);
            entry.insert("words", n.subtreeWords);
            m_toc.append(entry);
        }
    }
}

bool Backend::loadFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_errorMessage = tr("Could not open %1").arg(path);
        emit errorChanged();
        return false;
    }

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        m_errorMessage = tr("Invalid semantic tree JSON: %1").arg(err.errorString());
        emit errorChanged();
        return false;
    }

    const QJsonObject rootObj = doc.object();
    if (!rootObj.contains("root") || !rootObj.value("root").isObject()) {
        m_errorMessage = tr("File is missing a semantic tree root node.");
        emit errorChanged();
        return false;
    }

    m_nodes.clear();
    m_idToIndex.clear();
    m_expandedNodes.clear();
    m_collapsedNodes.clear();

    int wordCursor = 0;
    parseNode(rootObj.value("root").toObject(), -1, -1, -1, wordCursor);

    const QJsonObject meta = rootObj.value("metadata").toObject();
    m_bookTitle = meta.value("title").toString(m_nodes[0].title);
    m_bookAuthor = meta.value("author").toString();
    m_filePath = path;
    m_totalWords = std::max(1, m_nodes[0].subtreeWords);
    m_minWords = std::min(kMinSliderWords, m_totalWords);
    m_targetWords = std::clamp(kDefaultTargetWords, m_minWords, m_totalWords);
    m_anchorWord = 0;
    m_errorMessage.clear();

    buildToc();
    emit errorChanged();
    emit bookChanged();
    recomputeFrontier(true);
    return true;
}

bool Backend::loadDefaultIfAvailable() {
    const QString candidate = QDir::homePath()
        + QStringLiteral("/Work/carnegie-autobiography/data/carnegie_tree_structural.json");
    if (QFile::exists(candidate))
        return loadFile(candidate);
    return false;
}

void Backend::openFileDialog() {
    // Use xdg-desktop-portal FileChooser over D-Bus rather than QFileDialog.
    auto bus = QDBusConnection::sessionBus();
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.FileChooser"),
        QStringLiteral("OpenFile"));

    QVariantMap options;
    options.insert(QStringLiteral("modal"), true);
    msg << QString() << tr("Open semantic tree") << options;

    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher]() {
        watcher->deleteLater();
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        if (reply.isError()) {
            m_errorMessage = tr("Could not open file chooser: %1").arg(reply.error().message());
            emit errorChanged();
            return;
        }
        const QString handlePath = reply.value().path();
        QDBusConnection::sessionBus().connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            handlePath,
            QStringLiteral("org.freedesktop.portal.Request"),
            QStringLiteral("Response"),
            this,
            SLOT(handlePortalResponse(uint, QVariantMap)));
    });
}

void Backend::handlePortalResponse(uint response, const QVariantMap &results) {
    if (response != 0)
        return;
    const QStringList uris = results.value(QStringLiteral("uris")).toStringList();
    if (!uris.isEmpty()) {
        const QString localPath = QUrl(uris.first()).toLocalFile();
        if (!localPath.isEmpty())
            loadFile(localPath);
    }
}

void Backend::setTargetWords(int words) {
    if (!loaded())
        return;
    const int clamped = std::clamp(words, m_minWords, m_totalWords);
    if (clamped == m_targetWords)
        return;
    m_targetWords = clamped;
    recomputeFrontier(true);
}

void Backend::setLengthSlider(double position) {
    if (!loaded())
        return;
    const double p = std::clamp(position, 0.0, 1.0);
    if (p >= 0.999) {
        setTargetWords(m_totalWords);
        return;
    }
    const double lo = std::log(static_cast<double>(std::max(1, m_minWords)));
    const double hi = std::log(static_cast<double>(m_totalWords));
    const int words = static_cast<int>(std::round(std::exp(lo + p * (hi - lo))));
    setTargetWords(words);
}

void Backend::stepLength(double factor) {
    if (!loaded() || factor <= 0.0)
        return;
    int next = static_cast<int>(std::round(m_targetWords * factor));
    if (factor > 1.0 && next <= m_targetWords)
        next = m_targetWords + 50;
    else if (factor < 1.0 && next >= m_targetWords)
        next = std::max(m_minWords, m_targetWords - 50);
    setTargetWords(next);
}

void Backend::setPreset(int presetIndex) {
    if (!loaded())
        return;
    switch (presetIndex) {
    case 1: setTargetWords(500); break;
    case 2: setTargetWords(2500); break;
    case 3: setTargetWords(10000); break;
    case 4: setTargetWords(35000); break;
    case 5: setTargetWords(m_totalWords); break;
    default: break;
    }
}

void Backend::setFocusQuery(const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed == m_focusQuery)
        return;
    m_focusQuery = trimmed;
    if (loaded())
        recomputeFrontier(true);
}

void Backend::updateAnchorFromRow(int row, double fractionWithinRow) {
    const auto &entries = m_passages.entries();
    if (entries.empty())
        return;
    const int clampedRow = std::clamp(row, 0, static_cast<int>(entries.size()) - 1);
    const SemanticNode &node = m_nodes[static_cast<size_t>(entries[static_cast<size_t>(clampedRow)].nodeIdx)];
    const double f = std::clamp(fractionWithinRow, 0.0, 0.999);
    const int span = std::max(1, node.wordEnd - node.wordStart);
    m_anchorWord = std::clamp(node.wordStart + static_cast<int>(std::round(f * span)), 0, m_totalWords);
    m_passages.setAnchorRow(clampedRow);
    updateLocationMetaFromRow(clampedRow);
    emit locationChanged();
}

void Backend::jumpToWord(int wordOffset) {
    if (!loaded())
        return;
    m_anchorWord = std::clamp(wordOffset, 0, m_totalWords);
    const int row = findBestRowForWord(m_passages.entries(), m_anchorWord);
    m_passages.setAnchorRow(row);
    updateLocationMetaFromRow(row);
    emit locationChanged();
    emit anchorRestored(row, 0.0);
}

void Backend::toggleExpandRow(int row) {
    const auto &entries = m_passages.entries();
    if (row < 0 || row >= static_cast<int>(entries.size()))
        return;
    const FrontierEntry &fe = entries[static_cast<size_t>(row)];
    const int nodeIdx = fe.nodeIdx;
    const SemanticNode &node = m_nodes[static_cast<size_t>(nodeIdx)];

    // Anchor on the clicked passage so it stays right under the reader's eyes.
    m_anchorWord = node.wordStart;

    if (fe.canExpand) {
        m_collapsedNodes.remove(nodeIdx);
        m_expandedNodes.insert(nodeIdx);
        recomputeFrontier(true);
    } else if (fe.canCollapse) {
        collapseRow(row);
    }
}

void Backend::collapseRow(int row) {
    const auto &entries = m_passages.entries();
    if (row < 0 || row >= static_cast<int>(entries.size()))
        return;
    const int nodeIdx = entries[static_cast<size_t>(row)].nodeIdx;
    const SemanticNode &node = m_nodes[static_cast<size_t>(nodeIdx)];
    m_anchorWord = node.wordStart;

    // If this node itself was expanded or has a parent that can collapse back, collapse it.
    if (m_expandedNodes.contains(nodeIdx)) {
        m_expandedNodes.remove(nodeIdx);
    } else if (node.parent > 0) {
        m_expandedNodes.remove(node.parent);
        m_collapsedNodes.insert(node.parent);
    }
    recomputeFrontier(true);
}

void Backend::resetOverrides() {
    if (!hasLocalOverrides())
        return;
    m_expandedNodes.clear();
    m_collapsedNodes.clear();
    recomputeFrontier(true);
}

double Backend::nodePriority(const SemanticNode &node, int deltaCost, const QStringList &focusTerms) const {
    double boost = 1.0;
    if (!focusTerms.isEmpty()) {
        const QString titleLow = node.title.toLower();
        int hits = 0;
        for (const QString &term : focusTerms) {
            if (titleLow.contains(term) || node.themes.contains(term) || node.entities.contains(term))
                ++hits;
        }
        if (hits > 0)
            boost += 0.75 * hits;
    }
    return (node.salience * (1.0 - 0.5 * node.redundancy) * boost)
        / std::log2(2.0 + static_cast<double>(std::max(1, deltaCost)));
}

void Backend::recomputeFrontier(bool restoreViewport) {
    if (m_nodes.empty())
        return;

    const QStringList focusTerms = m_focusQuery.toLower().split(' ', Qt::SkipEmptyParts);
    const auto rootTiers = availableTiers(m_nodes[0]);
    if (rootTiers.empty())
        return;

    std::vector<WorkingItem> frontier;
    frontier.push_back({0, rootTiers.front(), false});
    int currentWords = m_nodes[0].tiers[static_cast<int>(rootTiers.front())].words;

    // If targetWords == totalWords and no local collapse overrides, fast-path directly to full text.
    if (m_targetWords >= m_totalWords && m_collapsedNodes.isEmpty()) {
        frontier.clear();
        currentWords = 0;
        for (size_t i = 0; i < m_nodes.size(); ++i) {
            if (m_nodes[i].children.empty()) {
                const auto tiers = availableTiers(m_nodes[i]);
                if (!tiers.empty()) {
                    const Tier best = tiers.back();
                    frontier.push_back({static_cast<int>(i), best, false});
                    currentWords += m_nodes[i].tiers[static_cast<int>(best)].words;
                }
            }
        }
    } else {
        while (true) {
            enum class ActionKind { None, Upgrade, Expand };
            ActionKind bestKind = ActionKind::None;
            size_t bestIdx = 0;
            Tier bestTier = Tier::Title;
            std::vector<WorkingItem> bestChildren;
            int bestDelta = 0;
            double bestScore = -1.0;

            for (size_t i = 0; i < frontier.size(); ++i) {
                const WorkingItem &item = frontier[i];
                const SemanticNode &node = m_nodes[static_cast<size_t>(item.nodeIdx)];
                const auto tiers = availableTiers(node);
                auto it = std::find(tiers.begin(), tiers.end(), item.tier);
                const int curCost = node.tiers[static_cast<int>(item.tier)].words;

                // Option A: upgrade tier in-place.
                if (it != tiers.end() && (it + 1) != tiers.end() && !m_collapsedNodes.contains(item.nodeIdx)) {
                    const Tier nextTier = *(it + 1);
                    const int delta = node.tiers[static_cast<int>(nextTier)].words - curCost;
                    if (currentWords + delta <= m_targetWords) {
                        const double score = nodePriority(node, delta, focusTerms);
                        if (score > bestScore) {
                            bestScore = score;
                            bestKind = ActionKind::Upgrade;
                            bestIdx = i;
                            bestTier = nextTier;
                            bestDelta = delta;
                        }
                    }
                }

                // Option B: expand into children at their minimal tier.
                if (!node.children.empty() && !m_collapsedNodes.contains(item.nodeIdx)) {
                    std::vector<WorkingItem> childItems;
                    int childWords = 0;
                    for (int cIdx : node.children) {
                        const SemanticNode &ch = m_nodes[static_cast<size_t>(cIdx)];
                        const auto cTiers = availableTiers(ch);
                        if (cTiers.empty())
                            continue;
                        if (ch.droppable && m_targetWords < 3000 && ch.salience < 0.5
                            && !m_expandedNodes.contains(cIdx))
                            continue;
                        childItems.push_back({cIdx, cTiers.front(), false});
                        childWords += ch.tiers[static_cast<int>(cTiers.front())].words;
                    }
                    if (!childItems.empty()) {
                        const int delta = childWords - curCost;
                        if (currentWords + delta <= m_targetWords) {
                            const double score = nodePriority(node, std::max(1, delta), focusTerms) * 1.15;
                            if (score > bestScore) {
                                bestScore = score;
                                bestKind = ActionKind::Expand;
                                bestIdx = i;
                                bestChildren = std::move(childItems);
                                bestDelta = delta;
                            }
                        }
                    }
                }
            }

            if (bestKind == ActionKind::None)
                break;

            if (bestKind == ActionKind::Upgrade) {
                frontier[bestIdx].tier = bestTier;
                currentWords += bestDelta;
            } else {
                frontier.erase(frontier.begin() + static_cast<ptrdiff_t>(bestIdx));
                frontier.insert(frontier.begin() + static_cast<ptrdiff_t>(bestIdx),
                                bestChildren.begin(), bestChildren.end());
                currentWords += bestDelta;
            }
        }
    }

    // Apply explicit local user expansions (click/Space) so the user can zoom
    // into any passage in place without shifting the global length slider.
    if (!m_expandedNodes.isEmpty()) {
        bool changed = true;
        int guard = 0;
        while (changed && guard++ < 8) {
            changed = false;
            std::vector<WorkingItem> nextFrontier;
            nextFrontier.reserve(frontier.size() + 16);
            for (const WorkingItem &item : frontier) {
                if (m_expandedNodes.contains(item.nodeIdx)) {
                    const SemanticNode &node = m_nodes[static_cast<size_t>(item.nodeIdx)];
                    const auto tiers = availableTiers(node);
                    if (!node.children.empty()) {
                        for (int cIdx : node.children) {
                            const SemanticNode &ch = m_nodes[static_cast<size_t>(cIdx)];
                            const auto cTiers = availableTiers(ch);
                            if (cTiers.empty())
                                continue;
                            // Show children at summary/full if leaf, or gist/summary if intermediate.
                            const Tier childTier = ch.children.empty() ? cTiers.back() : cTiers.back();
                            nextFrontier.push_back({cIdx, childTier, true});
                        }
                        changed = true;
                        continue;
                    } else if (!tiers.empty() && item.tier != tiers.back()) {
                        nextFrontier.push_back({item.nodeIdx, tiers.back(), true});
                        changed = true;
                        continue;
                    }
                }
                nextFrontier.push_back(item);
            }
            frontier = std::move(nextFrontier);
        }
    }

    // Build final display entries with chapter headers and expand/collapse affordances.
    std::vector<FrontierEntry> display;
    display.reserve(frontier.size());
    int totalRendered = 0;
    int lastChapterIdx = -1;

    for (const WorkingItem &item : frontier) {
        const SemanticNode &node = m_nodes[static_cast<size_t>(item.nodeIdx)];
        const auto tiers = availableTiers(node);
        totalRendered += node.tiers[static_cast<int>(item.tier)].words;

        FrontierEntry fe;
        fe.nodeIdx = item.nodeIdx;
        fe.tier = item.tier;
        fe.locallyPinned = item.locallyPinned || m_expandedNodes.contains(item.nodeIdx);
        fe.canExpand = !node.children.empty() || (!tiers.empty() && item.tier != tiers.back());
        fe.canCollapse = (node.parent > 0) || m_expandedNodes.contains(item.nodeIdx);

        if (node.chapterIdx >= 0 && node.chapterIdx != lastChapterIdx
            && node.nodeType != "chapter" && node.nodeType != "part" && node.nodeType != "book") {
            fe.showChapterHeader = true;
            fe.chapterHeaderTitle = m_nodes[static_cast<size_t>(node.chapterIdx)].title;
        }
        if (node.chapterIdx >= 0)
            lastChapterIdx = node.chapterIdx;

        display.push_back(std::move(fe));
    }

    m_renderedWords = totalRendered;
    const int newAnchorRow = findBestRowForWord(display, m_anchorWord);

    // Compute exact fractional offset inside the new anchor item so the viewport lands seamlessly.
    double anchorFrac = 0.0;
    if (!display.empty() && newAnchorRow >= 0 && newAnchorRow < static_cast<int>(display.size())) {
        const SemanticNode &an = m_nodes[static_cast<size_t>(display[static_cast<size_t>(newAnchorRow)].nodeIdx)];
        const int span = std::max(1, an.wordEnd - an.wordStart);
        anchorFrac = std::clamp(static_cast<double>(m_anchorWord - an.wordStart) / static_cast<double>(span), 0.0, 0.95);
    }

    m_passages.setEntries(&m_nodes, std::move(display), newAnchorRow);
    updateLocationMetaFromRow(newAnchorRow);

    emit squishChanged();
    emit locationChanged();
    if (restoreViewport)
        emit anchorRestored(newAnchorRow, anchorFrac);
}

int Backend::findBestRowForWord(const std::vector<FrontierEntry> &entries, int wordOffset) const {
    if (entries.empty())
        return 0;

    int bestRow = 0;
    int bestDist = std::numeric_limits<int>::max();

    for (size_t i = 0; i < entries.size(); ++i) {
        const SemanticNode &n = m_nodes[static_cast<size_t>(entries[i].nodeIdx)];
        if (wordOffset >= n.wordStart && wordOffset < n.wordEnd)
            return static_cast<int>(i);

        const int dist = (wordOffset < n.wordStart)
            ? (n.wordStart - wordOffset)
            : (wordOffset - n.wordEnd);
        if (dist < bestDist) {
            bestDist = dist;
            bestRow = static_cast<int>(i);
        }
    }
    return bestRow;
}

void Backend::updateLocationMetaFromRow(int row) {
    const auto &entries = m_passages.entries();
    if (entries.empty() || row < 0 || row >= static_cast<int>(entries.size())) {
        m_currentChapterIdx = -1;
        m_currentChapterTitle.clear();
        m_currentPage.clear();
        return;
    }

    const SemanticNode &n = m_nodes[static_cast<size_t>(entries[static_cast<size_t>(row)].nodeIdx)];
    if (n.chapterIdx >= 0) {
        m_currentChapterIdx = n.chapterIdx;
        m_currentChapterTitle = m_nodes[static_cast<size_t>(n.chapterIdx)].title;
    } else if (n.partIdx >= 0) {
        m_currentChapterIdx = n.partIdx;
        m_currentChapterTitle = m_nodes[static_cast<size_t>(n.partIdx)].title;
    } else {
        m_currentChapterIdx = -1;
        m_currentChapterTitle = m_bookTitle;
    }
    QString p = !n.pageStart.isEmpty() ? n.pageStart : n.pageEnd;
    p.remove(QStringLiteral("[Pg "));
    p.remove(QStringLiteral("]"));
    p.remove(QStringLiteral("["));
    m_currentPage = p.trimmed();
}
