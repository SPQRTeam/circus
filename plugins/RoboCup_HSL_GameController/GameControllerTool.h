#pragma once

#include <GameController.h>
#include <RoboCupGameControlData.h>

#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>
#include <array>
#include <cstdlib>
#include <functional>
#include <optional>
#include <vector>

#include "GameControllerActions.h"
#include "GameControllerBridge.h"

// Operator interface of the official GameController, in the side panel of the window. The controls
// and the rules for showing and enabling them follow the React frontend
// (external/GameController/frontend/src/components/main); the layout is compact, for the panel:
// clock and game state on top, one column per team, penalty calls and undo at the bottom.

namespace spqr {

namespace gcui {

// Jersey colors as named by the frontend, indexed by the TEAM_* values of the control message.
inline QString colorName(uint8_t colour) {
    static const char* names[] = {"blue", "red", "yellow", "black", "white", "green", "orange", "purple", "brown", "gray"};
    return colour < 10 ? names[colour] : "gray";
}

// Jersey colors, readable on the dark panel: team names and the stripe of the player buttons.
inline QString jerseyColor(const QString& color) {
    static const QMap<QString, QString> colors = {
        {"red", "#ef4444"},   {"blue", "#3b82f6"},   {"yellow", "#facc15"}, {"black", "#9ca3af"}, {"white", "#f3f4f6"},
        {"green", "#22c55e"}, {"orange", "#fb923c"}, {"purple", "#a855f7"}, {"brown", "#b45309"}, {"gray", "#6b7280"},
    };
    return colors.value(color, "#9ca3af");
}

constexpr const char* kText = "#e6e6e6";
constexpr const char* kTextDim = "#8a8d93";
constexpr const char* kTextDisabled = "#5f6267";

inline QString capitalized(const QString& text) {
    return text.isEmpty() ? text : text.left(1).toUpper() + text.mid(1);
}

inline QString formatMMSS(int rawSeconds) {
    QString sign = rawSeconds < 0 ? "-" : "";
    int seconds = std::abs(rawSeconds);
    return sign + QString("%1:%2").arg(seconds / 60, 2, 10, QChar('0')).arg(seconds % 60, 2, 10, QChar('0'));
}

// The flash animations of the frontend switch to yellow during the second half of every second.
inline bool flashOn() {
    return QTime::currentTime().msec() >= 500;
}

// penaltyDescriptions in PlayerButton.jsx.
inline QString penaltyDescription(uint8_t penalty) {
    switch (penalty) {
        case PENALTY_ILLEGAL_POSITIONING:
            return "Illegal Positioning";
        case PENALTY_MOTION_IN_SET:
            return "Motion in Set";
        case PENALTY_MOTION_IN_STOP:
            return "Motion in Stop";
        case PENALTY_LOCAL_GAME_STUCK:
            return "Local Game Stuck";
        case PENALTY_INCAPABLE_ROBOT:
            return "Incapable Robot";
        case PENALTY_PICK_UP:
            return "Picked Up";
        case PENALTY_BALL_HOLDING:
            return "Ball Holding";
        case PENALTY_LEAVING_THE_FIELD:
            return "Leaving the Field";
        case PENALTY_PLAYING_WITH_ARMS_HANDS:
            return "Arms / Hands";
        case PENALTY_PUSHING:
            return "Pushing";
        case PENALTY_CAUTIONED:
            return "Cautioned";
        case PENALTY_SENT_OFF:
            return "Sent Off";
        case PENALTY_SUBSTITUTE:
            return "Substitute";
        default:
            return "No Penalty";
    }
}

// The sizes below are those of the React frontend (Tailwind px), scaled down for the side panel.
constexpr double kFontScale = 0.75;
constexpr double kSizeScale = 0.5;

inline int font(int px) {
    return static_cast<int>(px * kFontScale + 0.5);
}

inline int dp(int px) {
    return static_cast<int>(px * kSizeScale + 0.5);
}

inline QString labelStyle(const QString& color, int fontPx, int weight = 400) {
    return QString("QLabel { color: %1; background: transparent; border: none; font-size: %2px; font-weight: %3; }")
        .arg(color)
        .arg(font(fontPx))
        .arg(weight);
}

inline QLabel* makeLabel(const QString& text, int fontPx, QWidget* parent, int weight = 400) {
    QLabel* label = new QLabel(text, parent);
    label->setStyleSheet(labelStyle(kText, fontPx, weight));
    return label;
}

// Keeps the space of a widget in the layout while it is hidden (the "invisible" class).
inline void retainSize(QWidget* widget) {
    QSizePolicy policy = widget->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    widget->setSizePolicy(policy);
}

}  // namespace gcui

enum class GcPhase { FirstHalf, SecondHalf, FirstExtraHalf, SecondExtraHalf, PenaltyShootout };
enum class GcState { Initial, Ready, Set, Playing, Finished, Timeout };

// The game as the frontend sees it, derived from the true control message.
struct GcGame {
        RoboCupGameControlData data{};
        GcPhase phase = GcPhase::FirstHalf;
        GcState state = GcState::Initial;
        int kickingSide = -1;  // 0 = home, 1 = away, -1 = none
        bool stopped = false;

        bool isShootout() const {
            return phase == GcPhase::PenaltyShootout;
        }

        std::optional<RoboCup::Side> kickingTeamSide() const {
            if (kickingSide < 0) {
                return std::nullopt;
            }
            return kickingSide == 0 ? RoboCup::Side::home : RoboCup::Side::away;
        }
};

// Selection shared by both team panels and the penalty panel.
struct GcSelection {
        int penaltyCall = -1;      // index in gcaction::penaltyCalls(), -1 if none is selected
        bool alternative = false;  // shift key: early unpenalize / goalkeeper selection
};

// ActionButton / PenaltyButton of the frontend.
class GcButton : public QPushButton {
    public:
        explicit GcButton(const QString& text, QWidget* parent = nullptr, int fontPx = 15) : QPushButton(parent), fontPx_(fontPx) {
            label_ = new QLabel(text, this);
            label_->setAlignment(Qt::AlignCenter);
            label_->setWordWrap(true);
            label_->setAttribute(Qt::WA_TransparentForMouseEvents);
            QVBoxLayout* layout = new QVBoxLayout(this);
            layout->setContentsMargins(gcui::dp(6), gcui::dp(4), gcui::dp(6), gcui::dp(4));
            layout->addWidget(label_);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            setFixedHeight(gcui::dp(64));
            setFocusPolicy(Qt::NoFocus);
            restyle();
        }

        void setLabel(const QString& text) {
            if (label_->text() != text) {
                label_->setText(text);
            }
        }

        // Illegal buttons are dimmed, active ones (the running set play, a selected call) highlighted.
        void setState(bool legal, bool active = false) {
            if (legal == legal_ && active == active_) {
                return;
            }
            legal_ = legal;
            active_ = active;
            setEnabled(legal);
            restyle();
        }

        QSize sizeHint() const override {
            return QSize(gcui::dp(80), gcui::dp(40));
        }

        QSize minimumSizeHint() const override {
            return QSize(gcui::dp(40), gcui::dp(36));
        }

    private:
        void restyle() {
            const QString background = active_ ? "#2f5fb3" : (legal_ ? "#3a3d42" : "#26282b");
            const QString border = active_ ? "#4d8df7" : (legal_ ? "#4a4d52" : "#303236");
            const QString foreground = active_ ? "#ffffff" : (legal_ ? gcui::kText : gcui::kTextDisabled);
            setStyleSheet(QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; } QPushButton:hover:enabled { "
                                  "border-color: #6b6e73; }")
                              .arg(background, border));
            label_->setStyleSheet(gcui::labelStyle(foreground, fontPx_));
        }

        QLabel* label_;
        int fontPx_;
        bool legal_ = false;
        bool active_ = false;
};

// PlayerButton of the frontend, on one line: number, jersey color or penalty (or its timer), and
// connection status, with a stripe of the jersey color.
class GcPlayerButton : public QPushButton {
    public:
        explicit GcPlayerButton(QWidget* parent = nullptr) : QPushButton(parent) {
            QHBoxLayout* layout = new QHBoxLayout(this);
            layout->setContentsMargins(gcui::dp(16), 0, gcui::dp(12), 0);
            layout->setSpacing(gcui::dp(12));
            numberLabel_ = createLabel(20);
            numberLabel_->setFixedWidth(gcui::dp(40));
            textLabel_ = createLabel(14);
            textLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            statusLabel_ = createLabel(16);
            layout->addWidget(numberLabel_);
            layout->addWidget(textLabel_, 1);
            layout->addWidget(statusLabel_);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            setFixedHeight(gcui::dp(60));
            setFocusPolicy(Qt::NoFocus);
        }

        // number == 0 shows only the jersey color (selection of the jersey in the shoot-out).
        // connection: 2 = good, 1 = bad, 0 = offline (ConnectionStatusIndicatorIcon).
        void setContent(const QString& color, uint8_t number, const QString& penalty, bool legal, bool flash, int connection = 0) {
            numberLabel_->setVisible(number != 0);
            numberLabel_->setText(QString::number(number));
            statusLabel_->setVisible(number != 0);
            statusLabel_->setText(connection >= 2 ? "●" : connection >= 1 ? "◐" : "○");
            textLabel_->setText(penalty.isEmpty() ? gcui::capitalized(color) : penalty);
            setEnabled(legal);

            const QString background = flash ? "#facc15" : (penalty.isEmpty() ? "#2b2d30" : "#3a2a2a");
            const QString foreground = flash ? "#111111" : (legal ? gcui::kText : gcui::kTextDisabled);
            const QString status = connection >= 2 ? "#22c55e" : connection >= 1 ? "#facc15" : "#ef4444";
            const QString style = background + foreground + status + color;
            if (style == style_)
                return;
            style_ = style;
            setStyleSheet(QString("QPushButton { background-color: %1; border: 1px solid #3a3d42; border-left: %2px solid %3; border-radius: 4px; }"
                                  "QPushButton:hover:enabled { border-color: #6b6e73; border-left-color: %3; }")
                              .arg(background)
                              .arg(gcui::dp(8))
                              .arg(gcui::jerseyColor(color)));
            numberLabel_->setStyleSheet(gcui::labelStyle(foreground, 20, 700));
            textLabel_->setStyleSheet(gcui::labelStyle(foreground, 14));
            statusLabel_->setStyleSheet(gcui::labelStyle(status, 16));
        }

    private:
        QLabel* createLabel(int fontPx) {
            QLabel* label = gcui::makeLabel("", fontPx, this);
            label->setAlignment(Qt::AlignCenter);
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            return label;
        }

        QLabel* numberLabel_;
        QLabel* textLabel_;
        QLabel* statusLabel_;
        QString style_;
};

// TeamPanel.jsx: name and score, statistics, the team buttons and the players.
class GcTeamPanel : public QWidget {
    public:
        GcTeamPanel(RoboCup::Side side, GcSelection& selection, std::function<void()> changed, QWidget* parent = nullptr)
            : QWidget(parent), side_(side), index_(side == RoboCup::Side::home ? 0 : 1), selection_(selection), changed_(std::move(changed)) {
            QVBoxLayout* column = new QVBoxLayout(this);
            column->setContentsMargins(0, 0, 0, 0);
            column->setSpacing(gcui::dp(8));

            // Kicking dot, name and score
            QHBoxLayout* header = new QHBoxLayout();
            header->setSpacing(gcui::dp(8));
            kickingDot_ = gcui::makeLabel("●", 14, this);
            gcui::retainSize(kickingDot_);
            nameLabel_ = gcui::makeLabel("", 18, this, 600);
            scoreLabel_ = gcui::makeLabel("0", 32, this, 700);
            header->addWidget(kickingDot_);
            header->addWidget(nameLabel_, 1);
            header->addWidget(scoreLabel_);
            column->addLayout(header);

            // Messages (or penalty shots) and penalty counter
            QHBoxLayout* stats = new QHBoxLayout();
            messagesTitle_ = gcui::makeLabel("Messages:", 13, this);
            messagesValue_ = gcui::makeLabel("", 13, this, 600);
            QLabel* penaltiesTitle = gcui::makeLabel("Penalties:", 13, this);
            penaltiesValue_ = gcui::makeLabel("0", 13, this, 600);
            for (QLabel* title : {messagesTitle_, penaltiesTitle})
                title->setStyleSheet(gcui::labelStyle(gcui::kTextDim, 13));
            stats->addWidget(messagesTitle_);
            stats->addWidget(messagesValue_);
            stats->addStretch(1);
            stats->addWidget(penaltiesTitle);
            stats->addWidget(penaltiesValue_);
            column->addLayout(stats);

            goal_ = createButton("Goal", [this]() { gcaction::goal(side_).apply(); });
            timeout_ = createButton("Timeout", [this]() { gcaction::timeout(side_).apply(); });
            substitute_ = createButton("Substitute", [this]() { onSubstituteClicked(); });
            directFreeKick_ = createSetPlayButton("Direct Free Kick", RoboCup::SetPlay::directFreeKick);
            indirectFreeKick_ = createSetPlayButton("Indirect Free Kick", RoboCup::SetPlay::indirectFreeKick);
            penaltyKick_ = createSetPlayButton("Penalty Kick", RoboCup::SetPlay::penaltyKick);
            throwIn_ = createSetPlayButton("Throw-in", RoboCup::SetPlay::throwIn);
            goalKick_ = createSetPlayButton("Goal Kick", RoboCup::SetPlay::goalKick);
            cornerKick_ = createSetPlayButton("Corner Kick", RoboCup::SetPlay::cornerKick);
            QGridLayout* grid = new QGridLayout();
            grid->setSpacing(gcui::dp(8));
            const std::array<GcButton*, 9> buttons{goal_,        timeout_, substitute_, directFreeKick_, indirectFreeKick_,
                                                   penaltyKick_, throwIn_, goalKick_,   cornerKick_};
            for (int i = 0; i < 9; ++i)
                grid->addWidget(buttons[i], i / 3, i % 3);
            column->addLayout(grid);

            QScrollArea* scroll = new QScrollArea(this);
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidgetResizable(true);
            scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            scroll->setStyleSheet("QScrollArea { background: transparent; border: none; }");
            QWidget* players = new QWidget();
            players->setAttribute(Qt::WA_StyledBackground, false);
            players->setStyleSheet("background: transparent;");
            QVBoxLayout* playerList = new QVBoxLayout(players);
            playerList->setContentsMargins(0, 0, 0, 0);
            playerList->setSpacing(gcui::dp(6));

            for (bool goalkeeper : {true, false}) {
                GcPlayerButton* button = new GcPlayerButton(players);
                button->hide();
                connect(button, &QPushButton::clicked, this, [this, goalkeeper]() {
                    select_ = {Select::PsoPlayer, 0, goalkeeper};
                    changed_();
                });
                playerList->addWidget(button);
                (goalkeeper ? psoGoalkeeperColor_ : psoFieldPlayerColor_) = button;
            }
            for (uint8_t number = 1; number <= RoboCup::PlayerNumber_MAX; ++number) {
                GcPlayerButton* button = new GcPlayerButton(players);
                button->hide();  // until the GameController runs
                connect(button, &QPushButton::clicked, this, [this, number]() { onPlayerClicked(number); });
                playerList->addWidget(button);
                players_[number - 1] = button;
            }
            playerList->addStretch(1);
            scroll->setWidget(players);
            column->addWidget(scroll, 1);
        }

        void refresh(const GcGame& game) {
            game_ = game;

            const TeamInfo& team = game.data.teams[index_];
            QString fieldPlayerColor = gcui::colorName(team.fieldPlayerColour);
            QString goalkeeperColor = gcui::colorName(team.goalkeeperColour);
            bool shootout = game.isShootout();

            kickingDot_->setVisible(game.kickingSide == index_);
            nameLabel_->setText(QString::fromStdString(GameControllerBridge::instance().teamName(side_)));
            nameLabel_->setStyleSheet(gcui::labelStyle(gcui::jerseyColor(fieldPlayerColor), 18, 600));
            kickingDot_->setStyleSheet(gcui::labelStyle(gcui::jerseyColor(fieldPlayerColor), 14));
            scoreLabel_->setText(QString::number(team.score));
            if (shootout) {
                messagesTitle_->setText(game.kickingSide == index_ ? "Shot:" : "Shots:");
                messagesValue_->setText(QString::number(team.penaltyShot));
            } else {
                messagesTitle_->setText("Messages:");
                messagesValue_->setText(QString::number(team.messageBudget));
            }
            penaltiesValue_->setText(QString::number(GameControllerBridge::instance().penaltyCounters()[index_]));

            bool select = shootout || selection_.alternative || select_.type == Select::Goalkeeper;
            substitute_->setLabel(select ? "Select" : "Substitute");
            substitute_->setState(true, select_.type != Select::Default);
            timeout_->setState(gcaction::timeout(side_).isLegal());
            goal_->setState(gcaction::goal(side_).isLegal());
            refreshSetPlay(directFreeKick_, RoboCup::SetPlay::directFreeKick, SET_PLAY_DIRECT_FREE_KICK);
            refreshSetPlay(indirectFreeKick_, RoboCup::SetPlay::indirectFreeKick, SET_PLAY_INDIRECT_FREE_KICK);
            refreshSetPlay(penaltyKick_, RoboCup::SetPlay::penaltyKick, SET_PLAY_PENALTY_KICK);
            refreshSetPlay(throwIn_, RoboCup::SetPlay::throwIn, SET_PLAY_THROW_IN);
            refreshSetPlay(goalKick_, RoboCup::SetPlay::goalKick, SET_PLAY_GOAL_KICK);
            refreshSetPlay(cornerKick_, RoboCup::SetPlay::cornerKick, SET_PLAY_CORNER_KICK);

            bool chooseColor = select_.type == Select::PsoColor;
            psoGoalkeeperColor_->setVisible(chooseColor);
            psoFieldPlayerColor_->setVisible(chooseColor);
            if (chooseColor) {
                psoGoalkeeperColor_->setContent(goalkeeperColor, 0, "", true, false);
                psoFieldPlayerColor_->setContent(fieldPlayerColor, 0, "", true, false);
            }

            std::array<std::array<int, MAX_NUM_PLAYERS>, 2> connection = GameControllerBridge::instance().connectionStatus();
            for (uint8_t number = 1; number <= RoboCup::PlayerNumber_MAX; ++number) {
                GcPlayerButton* button = players_[number - 1];
                const RobotInfo& player = team.players[number - 1];
                bool substitute = player.penalty == PENALTY_SUBSTITUTE;
                bool shown = !chooseColor && (select_.type == Select::PsoPlayer ? true : select_.type == Select::PlayerIn ? substitute : !substitute);
                button->setVisible(shown);
                if (!shown) {
                    continue;
                }

                QString color;
                if (select_.type == Select::PsoPlayer) {
                    color = select_.goalkeeper ? goalkeeperColor : fieldPlayerColor;
                } else {
                    uint8_t wearer = select_.type == Select::PlayerIn ? select_.playerOut : number;
                    color = wearer == team.goalkeeper ? goalkeeperColor : fieldPlayerColor;
                }
                bool legal = select_.type != Select::Default || defaultPlayerAction(number).isLegal();

                bool timerStarted = player.penalty != PENALTY_NONE && player.secsTillUnpenalised > 0;
                QString penalty = timerStarted ? gcui::formatMMSS(player.secsTillUnpenalised) :
                                                 (player.penalty == PENALTY_NONE ? QString() : gcui::penaltyDescription(player.penalty));
                bool flash = timerStarted && player.secsTillUnpenalised < 10 && player.penalty != PENALTY_SENT_OFF
                             && player.penalty != PENALTY_SUBSTITUTE && player.penalty != PENALTY_MOTION_IN_SET && gcui::flashOn();
                button->setContent(color, number, penalty, legal, flash, connection[index_][number - 1]);
            }
        }

    private:
        enum class Select { Default, Goalkeeper, PlayerOut, PlayerIn, PsoColor, PsoPlayer };

        struct SelectState {
                Select type = Select::Default;
                uint8_t playerOut = 0;
                bool goalkeeper = false;
        };

        GcButton* createButton(const QString& text, std::function<void()> onClick) {
            GcButton* button = new GcButton(text, this, 13);
            connect(button, &QPushButton::clicked, this, [this, onClick]() {
                onClick();
                changed_();
            });
            return button;
        }

        GcButton* createSetPlayButton(const QString& text, RoboCup::SetPlay setPlay) {
            return createButton(text, [this, setPlay]() { gcaction::startSetPlay(side_, setPlay).apply(); });
        }

        void refreshSetPlay(GcButton* button, RoboCup::SetPlay setPlay, uint8_t code) {
            bool active = game_.data.setPlay == code && game_.kickingSide == index_;
            button->setState(gcaction::startSetPlay(side_, setPlay).isLegal(), active);
        }

        bool shift() const {
            return QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier;
        }

        GameControllerAction defaultPlayerAction(uint8_t number) const {
            if (selection_.penaltyCall >= 0) {
                return gcaction::penalize(side_, number, selection_.penaltyCall);
            }
            return gcaction::unpenalize(side_, number, selection_.alternative);
        }

        void onSubstituteClicked() {
            selection_.alternative = shift();
            const TeamInfo& team = game_.data.teams[index_];
            if (select_.type != Select::Default) {
                select_ = {};
            } else if (game_.isShootout()) {
                // If the goalkeeper doesn't have a special jersey color, its selection can be skipped.
                if (team.goalkeeperColour == team.fieldPlayerColour) {
                    select_ = {Select::PsoPlayer, 0, game_.kickingSide != index_};
                } else {
                    select_ = {Select::PsoColor};
                }
            } else if (selection_.alternative) {
                select_ = {Select::Goalkeeper};
            } else {
                select_ = {Select::PlayerOut};
            }
        }

        void onPlayerClicked(uint8_t number) {
            selection_.alternative = shift();
            switch (select_.type) {
                case Select::Default:
                    if (selection_.penaltyCall >= 0) {
                        gcaction::penalize(side_, number, selection_.penaltyCall).apply();
                        if (gcaction::penaltyCalls()[selection_.penaltyCall].second != RoboCup::PenaltyCall::motionInSet) {
                            selection_.penaltyCall = -1;
                        }
                    } else {
                        gcaction::unpenalize(side_, number, selection_.alternative).apply();
                    }
                    break;
                case Select::Goalkeeper:
                    gcaction::selectGoalkeeper(side_, number).apply();
                    select_ = {};
                    break;
                case Select::PlayerOut:
                    select_ = {Select::PlayerIn, number};
                    break;
                case Select::PlayerIn:
                    gcaction::substitute(side_, select_.playerOut, number).apply();
                    select_ = {};
                    break;
                case Select::PsoPlayer:
                    gcaction::selectPenaltyShotPlayer(side_, number, select_.goalkeeper).apply();
                    select_ = {};
                    break;
                case Select::PsoColor:
                    // The jersey buttons have their own handler.
                    break;
            }
            changed_();
        }

        RoboCup::Side side_;
        int index_;
        GcSelection& selection_;
        std::function<void()> changed_;
        SelectState select_;
        GcGame game_;

        QLabel* kickingDot_;
        QLabel* nameLabel_;
        GcButton* substitute_;
        GcButton* timeout_;
        GcButton* directFreeKick_;
        GcButton* throwIn_;
        GcButton* goal_;
        GcButton* indirectFreeKick_;
        GcButton* goalKick_;
        GcButton* penaltyKick_;
        GcButton* cornerKick_;
        QLabel* scoreLabel_;
        QLabel* messagesTitle_;
        QLabel* messagesValue_;
        QLabel* penaltiesValue_;
        GcPlayerButton* psoGoalkeeperColor_ = nullptr;
        GcPlayerButton* psoFieldPlayerColor_ = nullptr;
        std::array<GcPlayerButton*, RoboCup::PlayerNumber_MAX> players_{};
};

// CenterPanel.jsx: ClockPanel and StatePanel on top of the panel, PenaltyPanel (penaltyPanel()) at the
// bottom.
class GcCenterPanel : public QWidget {
    public:
        GcCenterPanel(GcSelection& selection, std::function<void()> changed, QWidget* parent = nullptr)
            : QWidget(parent), selection_(selection), changed_(std::move(changed)) {
            QVBoxLayout* column = new QVBoxLayout(this);
            column->setContentsMargins(0, 0, 0, 0);
            column->setSpacing(gcui::dp(12));

            column->addWidget(createClock());

            QWidget* stateWidget = new QWidget(this);
            stateGrid_ = new QGridLayout(stateWidget);
            stateGrid_->setContentsMargins(0, 0, 0, 0);
            stateGrid_->setSpacing(gcui::dp(8));
            for (int i = 0; i < 5; ++i) {
                stateGrid_->setColumnStretch(i, 1);
            }
            stopResume_ = createStateButton("Stop Play", [this]() { gcaction::stopPlay(game_.stopped).apply(); });
            secondHalf_ = createStateButton("Second Half", []() { gcaction::switchHalf().apply(); });
            shootoutLeft_ = createStateButton("Penalty Shots (Left Goal)",
                                              []() { gcaction::startPenaltyShootout(RoboCup::SideMapping::homeDefendsRightGoal).apply(); });
            shootoutRight_ = createStateButton("Penalty Shots (Right Goal)",
                                               []() { gcaction::startPenaltyShootout(RoboCup::SideMapping::homeDefendsLeftGoal).apply(); });
            extraTime_ = createStateButton("Extra Time", []() { gcaction::startExtraTime().apply(); });
            ready_ = createStateButton("Ready", [this]() { readyAction().apply(); });
            globalGameStuck_ = createStateButton("Global GS", []() { gcaction::globalGameStuck().apply(); });
            set_ = createStateButton("Set", [this]() { setAction().apply(); });
            playing_ = createStateButton("Playing", [this]() { playingAction().apply(); });
            ballFree_ = createStateButton("Ball Free", []() { gcaction::finishSetPlay().apply(); });
            finish_ = createStateButton("Finish", [this]() { finishAction().apply(); });
            refereeTimeout_ = createStateButton("Referee Timeout", []() { gcaction::timeout(std::nullopt).apply(); });
            column->addWidget(stateWidget);

            penaltyWidget_ = new QWidget();
            QWidget* penaltyWidget = penaltyWidget_;
            QGridLayout* penaltyGrid = new QGridLayout(penaltyWidget);
            penaltyGrid->setContentsMargins(0, 0, 0, 0);
            penaltyGrid->setSpacing(gcui::dp(8));
            const auto& calls = gcaction::penaltyCalls();
            for (size_t i = 0; i < calls.size(); ++i) {
                GcButton* button = new GcButton(QString::fromStdString(calls[i].first), penaltyWidget, 13);
                int index = static_cast<int>(i);
                connect(button, &QPushButton::clicked, this, [this, index]() {
                    selection_.penaltyCall = selection_.penaltyCall == index ? -1 : index;
                    changed_();
                });
                penaltyGrid->addWidget(button, index / 4, index % 4);
                penaltyButtons_.push_back(button);
            }
        }

        // The penalty calls, placed by the owner of the panel.
        QWidget* penaltyPanel() const {
            return penaltyWidget_;
        }

        void refresh(const GcGame& game) {
            game_ = game;
            refreshClock();
            refreshState();
            refreshPenalties();
        }

    private:
        QWidget* createClock() {
            QWidget* clock = new QWidget(this);
            QVBoxLayout* layout = new QVBoxLayout(clock);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);

            phaseLabel_ = gcui::makeLabel("", 13, clock);
            phaseLabel_->setAlignment(Qt::AlignCenter);
            phaseLabel_->setStyleSheet(gcui::labelStyle(gcui::kTextDim, 13));
            layout->addWidget(phaseLabel_);

            QHBoxLayout* timer = new QHBoxLayout();
            timer->setSpacing(gcui::dp(8));
            primaryTimer_ = gcui::makeLabel("", 34, clock, 600);
            primaryTimer_->setAlignment(Qt::AlignCenter);
            addAdditionalTime_ = new GcButton("+", clock);
            addAdditionalTime_->setFixedSize(gcui::dp(36), gcui::dp(36));
            connect(addAdditionalTime_, &QPushButton::clicked, this, [this]() {
                gcaction::addAdditionalTime().apply();
                changed_();
            });
            gcui::retainSize(addAdditionalTime_);
            // The "+" button sits at the right of the clock without moving it off center.
            timer->addStretch(1);
            timer->addSpacing(gcui::dp(36));
            timer->addWidget(primaryTimer_);
            QVBoxLayout* plus = new QVBoxLayout();
            plus->setContentsMargins(0, gcui::dp(6), 0, 0);
            plus->addWidget(addAdditionalTime_);
            plus->addStretch(1);
            timer->addLayout(plus);
            timer->addStretch(1);
            layout->addLayout(timer);

            stateLabel_ = gcui::makeLabel("", 14, clock, 600);
            stateLabel_->setAlignment(Qt::AlignCenter);
            layout->addWidget(stateLabel_);

            secondaryTimer_ = gcui::makeLabel("", 16, clock);
            secondaryTimer_->setAlignment(Qt::AlignCenter);
            gcui::retainSize(secondaryTimer_);
            layout->addWidget(secondaryTimer_);
            return clock;
        }

        GcButton* createStateButton(const QString& text, std::function<void()> onClick) {
            GcButton* button = new GcButton(text, this, 13);
            button->hide();
            connect(button, &QPushButton::clicked, this, [this, onClick]() {
                onClick();
                changed_();
            });
            return button;
        }

        bool inHalfTimeBreak() const {
            return ((game_.phase == GcPhase::FirstHalf || game_.phase == GcPhase::FirstExtraHalf) && game_.state == GcState::Finished)
                   || ((game_.phase == GcPhase::SecondHalf || game_.phase == GcPhase::SecondExtraHalf) && game_.state == GcState::Initial);
        }

        // getPhaseDescription in ClockPanel.jsx.
        QString phaseDescription() const {
            switch (game_.phase) {
                case GcPhase::FirstHalf:
                    return game_.state == GcState::Finished ? "Half-Time Break" : "First Half";
                case GcPhase::SecondHalf:
                    return game_.state == GcState::Initial ? "Half-Time Break" : "Second Half";
                case GcPhase::FirstExtraHalf:
                    return game_.state == GcState::Finished ? "Extra Time" : "First Extra Half";
                case GcPhase::SecondExtraHalf:
                    return game_.state == GcState::Initial ? "Extra Time" : "Second Extra Half";
                case GcPhase::PenaltyShootout:
                    return "Penalty Shoot-out";
            }
            return "";
        }

        // getStateDescription in ClockPanel.jsx. The control message reports a kick-off as no set
        // play, so a kick-off is recognized from the state (Ready / Set) or its running timer.
        QString stateDescription() const {
            switch (game_.state) {
                case GcState::Timeout:
                    return "Timeout";
                case GcState::Initial:
                    return "Initial";
                case GcState::Finished:
                    return "Finished";
                default:
                    break;
            }
            QString prefix;
            switch (game_.data.setPlay) {
                case SET_PLAY_DIRECT_FREE_KICK:
                    prefix = "Direct Free Kick";
                    break;
                case SET_PLAY_INDIRECT_FREE_KICK:
                    prefix = "Indirect Free Kick";
                    break;
                case SET_PLAY_PENALTY_KICK:
                    prefix = "Penalty Kick";
                    break;
                case SET_PLAY_THROW_IN:
                    prefix = "Throw-in";
                    break;
                case SET_PLAY_GOAL_KICK:
                    prefix = "Goal Kick";
                    break;
                case SET_PLAY_CORNER_KICK:
                    prefix = "Corner Kick";
                    break;
                default:
                    if (!game_.isShootout() && (game_.state != GcState::Playing || game_.data.secondaryTime != 0)) {
                        prefix = "Kick-off";
                    }
            }
            if (game_.state == GcState::Ready) {
                return prefix + " Ready";
            }
            if (game_.state == GcState::Set) {
                return prefix + " Set";
            }
            return prefix.isEmpty() ? "Playing" : prefix;
        }

        void refreshClock() {
            phaseLabel_->setText(phaseDescription());
            int remaining = game_.data.secsRemaining;
            primaryTimer_->setText(gcui::formatMMSS(remaining));
            bool flash = remaining < 10 && gcui::flashOn();
            primaryTimer_->setStyleSheet(gcui::labelStyle(flash ? "#facc15" : gcui::kText, 34, 600));
            addAdditionalTime_->setVisible(!game_.isShootout());
            addAdditionalTime_->setState(gcaction::addAdditionalTime().isLegal());
            stateLabel_->setText(stateDescription());
            secondaryTimer_->setVisible(game_.data.secondaryTime != 0);
            secondaryTimer_->setText(gcui::formatMMSS(game_.data.secondaryTime));
        }

        GameControllerAction readyAction() const {
            return gcaction::startSetPlay(game_.kickingTeamSide(), RoboCup::SetPlay::kickOff);
        }

        GameControllerAction setAction() const {
            return game_.isShootout() ? gcaction::waitForPenaltyShot() : gcaction::waitForSetPlay();
        }

        GameControllerAction playingAction() const {
            return game_.isShootout() ? gcaction::freePenaltyShot() : gcaction::freeSetPlay();
        }

        GameControllerAction finishAction() const {
            return game_.isShootout() ? gcaction::finishPenaltyShot() : gcaction::finishHalf();
        }

        // StatePanel.jsx: the buttons that are shown depend on the phase and state of the game, and
        // they are placed in a grid of 5 columns in this order.
        void refreshState() {
            bool shootout = game_.isShootout();
            GcState state = game_.state;
            bool readySetPlaying = state == GcState::Ready || state == GcState::Set || state == GcState::Playing;
            bool firstHalfFinished = (game_.phase == GcPhase::FirstHalf || game_.phase == GcPhase::FirstExtraHalf) && state == GcState::Finished;
            bool hasExtraTime = GameControllerBridge::instance().hasExtraTime();
            bool halfTimeBreak = inHalfTimeBreak();

            std::vector<std::pair<GcButton*, int>> items;
            items.push_back({stopResume_, 5});
            if (halfTimeBreak) {
                items.push_back({secondHalf_, 1});
            }
            if (game_.phase == (hasExtraTime ? GcPhase::SecondExtraHalf : GcPhase::SecondHalf) && state == GcState::Finished) {
                items.push_back({shootoutLeft_, 2});
                items.push_back({shootoutRight_, 2});
            }
            if (game_.phase == GcPhase::SecondHalf && state == GcState::Finished && hasExtraTime) {
                items.push_back({extraTime_, 4});
            }
            if (!shootout && (state == GcState::Initial || state == GcState::Timeout || firstHalfFinished)) {
                items.push_back({ready_, halfTimeBreak ? 3 : 4});
            }
            if (!shootout && state == GcState::Playing) {
                items.push_back({globalGameStuck_, 1});
            }
            if (shootout || state == GcState::Ready || state == GcState::Set) {
                items.push_back({set_, 1});
            }
            if (shootout || readySetPlaying) {
                items.push_back({playing_, shootout ? 2 : 1});
            }
            if (!shootout && readySetPlaying) {
                items.push_back({ballFree_, 1});
            }
            if (shootout || readySetPlaying) {
                items.push_back({finish_, 1});
            }
            items.push_back({refereeTimeout_, 1});
            layoutState(items);

            stopResume_->setLabel(game_.stopped ? "Resume Play" : "Stop Play");
            stopResume_->setState(gcaction::stopPlay(game_.stopped).isLegal(), game_.stopped);
            secondHalf_->setState(gcaction::switchHalf().isLegal());
            shootoutLeft_->setState(gcaction::startPenaltyShootout(RoboCup::SideMapping::homeDefendsRightGoal).isLegal());
            shootoutRight_->setState(gcaction::startPenaltyShootout(RoboCup::SideMapping::homeDefendsLeftGoal).isLegal());
            extraTime_->setState(gcaction::startExtraTime().isLegal());
            ready_->setState(readyAction().isLegal());
            globalGameStuck_->setState(gcaction::globalGameStuck().isLegal());
            set_->setState(setAction().isLegal());
            playing_->setState(playingAction().isLegal());
            ballFree_->setState(gcaction::finishSetPlay().isLegal());
            finish_->setState(finishAction().isLegal());
            refereeTimeout_->setState(gcaction::timeout(std::nullopt).isLegal());
        }

        // Places the buttons like CSS grid auto-placement: row by row, moving to the next row when
        // a button does not fit.
        void layoutState(const std::vector<std::pair<GcButton*, int>>& items) {
            if (items == stateLayout_) {
                return;
            }
            for (const auto& [button, span] : stateLayout_) {
                stateGrid_->removeWidget(button);
                button->hide();
            }
            int row = 0;
            int column = 0;
            for (const auto& [button, span] : items) {
                if (column + span > 5) {
                    ++row;
                    column = 0;
                }
                stateGrid_->addWidget(button, row, column, 1, span);
                button->show();
                column += span;
            }
            stateLayout_ = items;
        }

        // PenaltyPanel.jsx: a call is legal if it can be given to any player.
        void refreshPenalties() {
            for (size_t i = 0; i < penaltyButtons_.size(); ++i) {
                bool legal = false;
                for (RoboCup::Side side : {RoboCup::Side::home, RoboCup::Side::away}) {
                    for (uint8_t number = 1; number <= RoboCup::PlayerNumber_MAX && !legal; ++number) {
                        legal = gcaction::penalize(side, number, i).isLegal();
                    }
                }
                bool selected = selection_.penaltyCall == static_cast<int>(i);
                // A selected penalty call that is not legal anymore is deselected.
                if (selected && !legal) {
                    selection_.penaltyCall = -1;
                    selected = false;
                }
                penaltyButtons_[i]->setState(legal, selected);
            }
        }

        GcSelection& selection_;
        std::function<void()> changed_;
        GcGame game_;

        QLabel* phaseLabel_;
        QLabel* primaryTimer_;
        GcButton* addAdditionalTime_;
        QLabel* stateLabel_;
        QLabel* secondaryTimer_;

        QGridLayout* stateGrid_;
        std::vector<std::pair<GcButton*, int>> stateLayout_;
        GcButton* stopResume_;
        GcButton* secondHalf_;
        GcButton* shootoutLeft_;
        GcButton* shootoutRight_;
        GcButton* extraTime_;
        GcButton* ready_;
        GcButton* globalGameStuck_;
        GcButton* set_;
        GcButton* playing_;
        GcButton* ballFree_;
        GcButton* finish_;
        GcButton* refereeTimeout_;

        QWidget* penaltyWidget_;
        std::vector<GcButton*> penaltyButtons_;
};

// Main.jsx, rearranged for the side panel: clock and game state on top, the two teams side by side
// (swapped when the home team defends the right goal in the shoot-out), penalty calls and undo below.
class GameControllerTool : public QWidget {
        Q_OBJECT

    public:
        GameControllerTool(QWidget* parent = nullptr) : QWidget(parent) {
            QVBoxLayout* root = new QVBoxLayout(this);
            root->setContentsMargins(0, gcui::dp(8), 0, gcui::dp(16));  // the side bar gives the side margins
            root->setSpacing(gcui::dp(16));

            auto changed = [this]() { refresh(); };
            home_ = new GcTeamPanel(RoboCup::Side::home, selection_, changed, this);
            away_ = new GcTeamPanel(RoboCup::Side::away, selection_, changed, this);
            center_ = new GcCenterPanel(selection_, changed, this);
            root->addWidget(center_);

            teams_ = new QHBoxLayout();
            teams_->setSpacing(gcui::dp(24));
            placePanels(false);
            root->addLayout(teams_, 1);

            root->addWidget(sectionTitle("Penalties"));
            root->addWidget(center_->penaltyPanel());

            // UndoPanel.jsx: the most recent action is on the right.
            root->addWidget(sectionTitle("Undo"));
            QHBoxLayout* undo = new QHBoxLayout();
            undo->setSpacing(gcui::dp(8));
            for (uint32_t states = 1; states <= undoButtons_.size(); ++states) {
                GcButton* button = new GcButton("Undo", this, 12);
                connect(button, &QPushButton::clicked, this, [this, states]() {
                    gcaction::undo(states).apply();
                    refresh();
                });
                undoButtons_[states - 1] = button;
            }
            for (auto it = undoButtons_.rbegin(); it != undoButtons_.rend(); ++it) {
                undo->addWidget(*it, 1);
            }
            root->addLayout(undo);

            // Space stops play, as in StatePanel.jsx.
            QShortcut* stopShortcut = new QShortcut(QKeySequence(Qt::Key_Space), this);
            connect(stopShortcut, &QShortcut::activated, this, [this]() {
                gcaction::stopPlay(false).apply();
                refresh();
            });

            refreshTimer_ = new QTimer(this);
            connect(refreshTimer_, &QTimer::timeout, this, &GameControllerTool::refresh);
            refreshTimer_->start(200);
            refresh();
        }

    private:
        // Mirrors the GameController state; skipped while the tab is hidden.
        void refresh() {
            if (!isVisible())
                return;
            RoboCupGameControlData data{};
            bool running = GameControllerBridge::instance().readControlData(data, true);
            for (QWidget* widget : std::initializer_list<QWidget*>{home_, center_, away_, center_->penaltyPanel()}) {
                widget->setEnabled(running);
            }
            if (!running) {
                return;
            }

            GcGame game = toGame(data);
            selection_.alternative = QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier;

            // The frontend swaps the team panels with the sides of the field at half-time, but in
            // the simulator the robots keep their side for the whole game (see
            // GameControllerBridge::placeForNewHalf), so only the shoot-out side is followed.
            bool mirror = game.isShootout() && GameControllerBridge::instance().shootoutSides() == RoboCup::SideMapping::homeDefendsRightGoal;
            if (mirror != mirror_) {
                placePanels(mirror);
            }

            home_->refresh(game);
            center_->refresh(game);
            away_->refresh(game);

            std::vector<std::string> names = GameControllerBridge::instance().undoNames(undoButtons_.size());
            for (size_t i = 0; i < undoButtons_.size(); ++i) {
                undoButtons_[i]->setLabel(i < names.size() ? QString::fromStdString(names[i]) : "Undo");
                undoButtons_[i]->setState(gcaction::undo(static_cast<uint32_t>(i + 1)).isLegal());
            }
        }

        GcGame toGame(const RoboCupGameControlData& data) {
            GcGame game;
            game.data = data;
            game.stopped = data.stopped;
            if (data.kickingTeam != KICKING_TEAM_NONE) {
                game.kickingSide = data.teams[0].teamNumber == data.kickingTeam ? 0 : 1;
            }

            switch (data.gamePhase) {
                case GAME_PHASE_NORMAL:
                    lastPhase_ = data.firstHalf ? GcPhase::FirstHalf : GcPhase::SecondHalf;
                    break;
                case GAME_PHASE_EXTRA_TIME:
                    lastPhase_ = data.firstHalf ? GcPhase::FirstExtraHalf : GcPhase::SecondExtraHalf;
                    break;
                case GAME_PHASE_PENALTY_SHOOT_OUT:
                    lastPhase_ = GcPhase::PenaltyShootout;
                    break;
                default:
                    // A timeout keeps the phase in which it was taken.
                    break;
            }
            game.phase = lastPhase_;

            if (data.gamePhase == GAME_PHASE_TIMEOUT) {
                game.state = GcState::Timeout;
            } else {
                switch (data.state) {
                    case STATE_READY:
                        game.state = GcState::Ready;
                        break;
                    case STATE_SET:
                        game.state = GcState::Set;
                        break;
                    case STATE_PLAYING:
                        game.state = GcState::Playing;
                        break;
                    case STATE_FINISHED:
                        game.state = GcState::Finished;
                        break;
                    default:
                        game.state = GcState::Initial;
                }
            }
            return game;
        }

        QLabel* sectionTitle(const QString& text) {
            QLabel* label = gcui::makeLabel(text.toUpper(), 12, this, 600);
            label->setStyleSheet(gcui::labelStyle(gcui::kTextDim, 12, 600));
            return label;
        }

        void placePanels(bool mirror) {
            mirror_ = mirror;
            teams_->removeWidget(home_);
            teams_->removeWidget(away_);
            teams_->addWidget(mirror ? away_ : home_, 1);
            teams_->addWidget(mirror ? home_ : away_, 1);
        }

        GcSelection selection_;
        GcPhase lastPhase_ = GcPhase::FirstHalf;
        bool mirror_ = false;

        QHBoxLayout* teams_;
        GcTeamPanel* home_;
        GcTeamPanel* away_;
        GcCenterPanel* center_;
        std::array<GcButton*, 5> undoButtons_{};
        QTimer* refreshTimer_;
};

}  // namespace spqr
