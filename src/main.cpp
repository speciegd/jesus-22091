#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <unordered_map>

using namespace geode::prelude;

// Gap between two rectangles (0 if they overlap).
static float rectDistance(CCRect const& a, CCRect const& b) {
    float dx = std::max({a.getMinX() - b.getMaxX(), b.getMinX() - a.getMaxX(), 0.f});
    float dy = std::max({a.getMinY() - b.getMaxY(), b.getMinY() - a.getMaxY(), 0.f});
    return std::sqrt(dx * dx + dy * dy);
}


// Geode 6 no longer lets us read file settings via getSettingValue<std::filesystem::path>,
// so read the FileSettingV3 directly and turn whatever path type it holds into a string.
template <class P>
static std::string pathToString(P const& p) {
    if constexpr (requires { p.string(); }) return p.string();
    else if constexpr (requires { p.toString(); }) return p.toString();
    else return std::string(p);
}

static std::string getFileSetting(char const* key) {
    auto setting = Mod::get()->getSetting(key);
    if (auto file = cast::typeinfo_pointer_cast<FileSettingV3>(setting)) {
        return pathToString(file->getValue());
    }
    return {};
}

static bool fileExists(std::string const& path) {
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path(path), ec);
}


// Plays a sound file straight through FMOD (more reliable than FMODAudioEngine::playEffect
// for files that live inside a mod). Falls back to playEffect if anything fails.
static void playSoundFile(std::string const& path, float volume) {
    auto engine = FMODAudioEngine::get();
    if (!engine) return;

    static std::unordered_map<std::string, FMOD::Sound*> cache;
    if (engine->m_system) {
        FMOD::Sound* sound = nullptr;
        auto it = cache.find(path);
        if (it != cache.end()) {
            sound = it->second;
        } else if (engine->m_system->createSound(path.c_str(), FMOD_DEFAULT, nullptr, &sound) == FMOD_OK && sound) {
            cache[path] = sound;
        } else {
            sound = nullptr;
        }
        if (sound) {
            FMOD::Channel* channel = nullptr;
            if (engine->m_system->playSound(sound, nullptr, false, &channel) == FMOD_OK && channel) {
                channel->setVolume(volume);
                return;
            }
        }
    }
    log::warn("Direct FMOD playback failed for {}, falling back to playEffect", path);
    engine->playEffect(path, 1.f, 0.f, volume);
}

class $modify(JesusPlayLayer, PlayLayer) {
    struct Fields {
        std::vector<GameObject*> objects; // hazards + solids, cached once per level
        float sinceReset = 0.f;
        float sinceShown = 9999.f;
    };

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        auto& list = m_fields->objects;
        list.clear();
        if (!m_objects) return;
        for (auto obj : CCArrayExt<GameObject*>(m_objects)) {
            if (!obj) continue;
            auto t = obj->m_objectType;
            if (t == GameObjectType::Hazard || t == GameObjectType::Solid) {
                list.push_back(obj);
            }
        }
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        m_fields->sinceReset = 0.f;
        m_fields->sinceShown = 9999.f;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        auto f = m_fields.self();
        f->sinceReset += dt;
        f->sinceShown += dt;

        if (!m_player1 || m_player1->m_isDead) return;

        auto mod = Mod::get();
        if (f->sinceReset < mod->getSettingValue<double>("timeBeforeFirstAppearance")) return;
        if (f->sinceShown < mod->getSettingValue<double>("timeBetweenAppearances")) return;

        bool skipInvisible = mod->getSettingValue<bool>("skipInvisibleObjects");
        bool skipSolid = mod->getSettingValue<bool>("skipSolidObjects");
        float range = static_cast<float>(mod->getSettingValue<double>("sensitivity")) * 30.f;

        PlayerObject* players[2] = {m_player1, m_player2};
        for (auto player : players) {
            if (!player || !player->isVisible()) continue;
            CCRect pr = player->getObjectRect();
            float px = pr.getMidX();

            for (auto obj : f->objects) {
                // cheap horizontal reject before doing real math
                if (std::abs(obj->getPositionX() - px) > range + 120.f) continue;
                if (skipSolid && obj->m_objectType == GameObjectType::Solid) continue;
                if (skipInvisible && (!obj->isVisible() || obj->getOpacity() == 0)) continue;

                if (rectDistance(pr, obj->getObjectRect()) <= range) {
                    this->showJesus();
                    return;
                }
            }
        }
    }

    void showJesus() {
        auto mod = Mod::get();
        m_fields->sinceShown = 0.f;

        CCSprite* spr = nullptr;
        auto customImage = getFileSetting("customImage");
        if (fileExists(customImage)) {
            spr = CCSprite::create(customImage.c_str());
        }
        if (!spr) spr = CCSprite::create("jesus.png"_spr);
        if (!spr) return;

        auto win = CCDirector::get()->getWinSize();
        spr->setPosition({win.width / 2.f, win.height / 2.f});
        float scale = std::min(win.width / spr->getContentWidth(), win.height / spr->getContentHeight());
        spr->setScale(scale);
        m_uiLayer->addChild(spr, 1000);

        float delay = static_cast<float>(mod->getSettingValue<double>("delayTime"));
        float fade = static_cast<float>(mod->getSettingValue<double>("fadeOutTime"));
        spr->runAction(CCSequence::create(
            CCDelayTime::create(delay),
            CCFadeOut::create(fade),
            CCRemoveSelf::create(),
            nullptr
        ));

        float volume = static_cast<float>(mod->getSettingValue<int64_t>("volume")) / 100.f;
        auto customSound = getFileSetting("customSound");
        if (fileExists(customSound)) {
            playSoundFile(customSound, volume);
        } else {
            auto bell = pathToString(mod->getResourcesDir() / "bell.ogg");
            if (fileExists(bell)) {
                playSoundFile(bell, volume);
            } else {
                log::warn("bell.ogg not found at {}", bell);
                FMODAudioEngine::get()->playEffect("bell.ogg"_spr, 1.f, 0.f, volume);
            }
        }
    }
};
