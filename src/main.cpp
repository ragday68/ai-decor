#include <Geode/Geode.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>
#include <algorithm>
#include <vector>

using namespace geode::prelude;

struct Style {
    ccColor3B bg, ground, line, object;
    int deco; // decoration object ID
};

static void applyStyle(LevelEditorLayer* editor, Style const& s) {
    auto setColor = [&](int channel, ccColor3B c) {
        if (auto a = editor->m_effectManager->getColorAction(channel)) {
            a->m_fromColor = c;
            a->m_toColor = c;
            a->m_color = c;
        }
    };
    setColor(1000, s.bg);
    setColor(1001, s.ground);
    setColor(1002, s.line);
    setColor(1004, s.object);

    // Put one decoration above each selected object
    std::vector<CCPoint> spots;
    if (auto selected = editor->m_editorUI->getSelectedObjects()) {
        for (auto obj : CCArrayExt<GameObject*>(selected)) {
            if (spots.size() >= 500) break;
            spots.push_back(obj->getPosition() + ccp(0.f, 30.f));
        }
    }
    for (auto const& p : spots) editor->createObject(s.deco, p, false);

    Notification::create(
        fmt::format("Style applied, {} decorations", spots.size()),
        NotificationIcon::Success
    )->show();
}

class DecorPopup : public Popup {
protected:
    LevelEditorLayer* m_editor = nullptr;
    TextInput* m_input = nullptr;
    async::TaskHolder<web::WebResponse> m_task;
    bool m_busy = false;

    void addButton(char const* text, CCPoint pos, geode::Function<void()> action) {
        auto btn = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create(text),
            [action = std::move(action)](auto) mutable { action(); }
        );
        btn->setPosition(pos);
        m_buttonMenu->addChild(btn);
    }

    bool init(LevelEditorLayer* editor) {
        if (!Popup::init(320.f, 220.f)) return false;
        m_editor = editor;
        this->setTitle("Level Decor");

        float w = m_mainLayer->getContentWidth();
        auto preset = [&](char const* name, CCPoint pos, Style s) {
            this->addButton(name, pos, [this, s] { applyStyle(m_editor, s); });
        };
        preset("Neon", {w * .28f, 160.f}, {{10,5,35}, {25,0,60}, {0,255,255}, {255,0,200}, 15});
        preset("Lava", {w * .72f, 160.f}, {{60,10,0}, {30,5,0}, {255,120,0}, {255,200,60}, 18});
        preset("Ice",  {w * .28f, 120.f}, {{90,160,220}, {40,90,160}, {255,255,255}, {200,240,255}, 48});
        preset("Dark", {w * .72f, 120.f}, {{12,12,12}, {0,0,0}, {150,150,150}, {220,220,220}, 41});

        m_input = TextInput::create(260.f, "Describe your style");
        m_input->setCommonFilter(CommonFilter::Any);
        m_input->setMaxCharCount(100);
        m_input->setPosition({w / 2, 75.f});
        m_mainLayer->addChild(m_input);

        this->addButton("Create with AI", {w / 2, 32.f}, [this] { this->askAI(); });
        return true;
    }

    void askAI() {
        if (m_busy) return;
        auto key = Mod::get()->getSettingValue<std::string>("api-key");
        auto wish = std::string(m_input->getString());
        if (key.empty() || wish.empty()) {
            FLAlertLayer::create("AI Decor",
                "Add your API key in mod settings and describe a style.", "OK")->show();
            return;
        }

        auto prompt =
            "Make a Geometry Dash level style: " + wish +
            ". Reply with JSON only: {\"bg\":[r,g,b],\"ground\":[r,g,b],"
            "\"line\":[r,g,b],\"object\":[r,g,b],\"deco\":id}. "
            "deco is one of 15,16,17 (rods), 18,19,20,21 (spiky decor), "
            "41 (chain), 48,49 (clouds).";

        auto body = matjson::makeObject({
            {"model", "claude-haiku-5-5"},
            {"max_tokens", 1000},
            {"messages", std::vector<matjson::Value>{
                matjson::makeObject({{"role", "user"}, {"content", prompt}})
            }}
        });

        auto req = web::WebRequest();
        req.header("x-api-key", key);
        req.header("anthropic-version", "2023-06-01");
        req.bodyJSON(body);

        m_busy = true;
        Notification::create("Thinking...", NotificationIcon::Loading)->show();
        m_task.spawn(
            req.post("https://api.anthropic.com/v1/messages"),
            [this](web::WebResponse res) { this->onReply(std::move(res)); }
        );
    }

    void fail(std::string const& why) {
        FLAlertLayer::create("AI Decor", why, "OK")->show();
    }

    void onReply(web::WebResponse res) {
        m_busy = false;
        if (!res.ok()) return fail(fmt::format("Request failed: {}", res.code()));

        auto json = res.json().unwrapOr(matjson::Value());
        std::string text;
        for (auto const& block : json["content"]) {
            text += block["text"].asString().unwrapOr("");
        }
        auto from = text.find('{');
        auto to = text.rfind('}');
        if (from == std::string::npos || to == std::string::npos || to < from)
            return fail("The AI reply had no style. Try again.");

        auto parsed = matjson::parse(text.substr(from, to - from + 1));
        if (!parsed) return fail("Could not read the style. Try again.");
        auto v = parsed.unwrap();

        auto color = [&](char const* name) {
            auto part = [&](int i) {
                return static_cast<GLubyte>(std::clamp<int>(
                    static_cast<int>(v[name][i].asInt().unwrapOr(128)), 0, 255));
            };
            return ccColor3B{part(0), part(1), part(2)};
        };
        int deco = static_cast<int>(v["deco"].asInt().unwrapOr(15));
        static constexpr int allowed[] = {15,16,17,18,19,20,21,41,48,49};
        if (std::find(std::begin(allowed), std::end(allowed), deco) == std::end(allowed))
            deco = 15;

        applyStyle(m_editor, {color("bg"), color("ground"), color("line"), color("object"), deco});
    }

public:
    static DecorPopup* create(LevelEditorLayer* editor) {
        auto ret = new DecorPopup;
        if (ret->init(editor)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(DecorPause, EditorPauseLayer) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorPauseLayer::init(editor)) return false;

        auto btn = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("Decor"),
            [editor](auto) { DecorPopup::create(editor)->show(); }
        );
        auto menu = CCMenu::create();
        menu->addChild(btn);
        menu->setPosition({CCDirector::get()->getWinSize().width / 2, 30.f});
        this->addChild(menu, 10);
        return true;
    }
};
