#include <client/app/client_app.hh>
#include <client/app/cosmetic_physics.hh>
#include <client/map/bullet_hole_model.hh>
#include <client/app/network_motion.hh>
#include <client/app/smoke_visibility.hh>
#include <shared/match_start.hh>
#include <shared/ammunition.hh>

#include <client/chat/chat_text.hh>
#include <client/map/brush_model.hh>
#include <client/map/map_prop_model.hh>
#include <client/editor/map_editor.hh>
#include <client/gamemode/bomb_mode.hh>
#include <client/gamemode/deathmatch_mode.hh>
#include <client/gamemode/gungame_mode.hh>
#include <client/gamemode/weapon_profiles.hh>
#include <client/gun/weapon_motion.hh>
#include <client/project_root.hh>
#include <server/host.hh>

#include <nexilis/client/create_client_config.hh>
#include <nexilis/client/packet.hh>
#include <nexilis/cmd_line_options.hh>
#include <nexilis/ports.hh>
#include <nexilis/udp_client.hh>
#include <nexilis/util.hh>

#include <shared/fall_death.hh>
#include <shared/brush_map.hh>
#include <shared/gamemode.hh>
#include <shared/network_tls.hh>
#include <shared/player_rules.hh>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <thread>

namespace nx3d::client
{

namespace blt = spear::physics::bullet;
namespace vk = spear::rendering::vulkan;

namespace
{
// Keep the original entries in place: settings.txt stores the selected index.
constexpr std::array<spear::BaseWindow::Size, 12> kResolutions{{
        {820, 640}, {1280, 720}, {1600, 900}, {1920, 1080},
        {1920, 1200}, {2048, 1080}, {2560, 1080}, {2560, 1440},
        {2560, 1600}, {3440, 1440}, {3840, 1600}, {3840, 2160}}};
constexpr std::array<int, 6> kFpsCaps{{0, 30, 60, 120, 144, 240}};
// Match the authority tick so each new position can use recent input.
constexpr float kMovementSendInterval = 1.0f / nx3d::kAuthorityTickRate;
constexpr std::array<const char*, 5> kPlayerParts{{
        "torso", "left_arm", "right_arm", "left_leg", "right_leg"}};

glm::mat4 rotateLimb(const glm::mat4& root, const glm::vec3& pivot, float angle)
{
    auto pose = glm::translate(root, pivot);
    pose = glm::rotate(pose, angle, glm::vec3(1.0f, 0.0f, 0.0f));
    return glm::translate(pose, -pivot);
}

std::string settingsPath()
{
    char* prefPath = SDL_GetPrefPath("nx3d", "nx-3D");
    if (!prefPath) return {};
    std::string path = std::string(prefPath) + "settings.txt";
    SDL_free(prefPath);
    return path;
}

/// Password-protected sessions use the server's shared join credential.
nexilis::client::ClientConfig clientConfig(const std::string& address,
                                           nexilis::server::AuthenticationMode mode,
                                           const std::string& pin, const std::string& password)
{
    auto config = mode == nexilis::server::AuthenticationMode::password_protected
            ? nexilis::client::createClientConfig(
                      address, password, "nx3d-" + std::to_string(nexilis::Util::getRandomUint64()),
                      password)
            : nexilis::client::ClientConfig{};
    if (mode != nexilis::server::AuthenticationMode::password_protected)
    {
        config.setBoostTCPAddress(address);
        config.setBoostUDPAddress(address);
        config.setMode(mode);
    }
    if (mode == nexilis::server::AuthenticationMode::tls)
    {
        if (nx3d::isValidPublicKeyPin(pin))
            config.setServerPublicKeySha256(pin);
        else
        {
            // Map tools do not connect; avoid requiring a pin for their unused protocol.
            config.setMode(nexilis::server::AuthenticationMode::default_mode);
            config.setTls(false);
        }
    }
    else
        config.setTls(false);
    return config;
}

/// Like nexilis::startClient, but asks for the room list repeatedly. Servers
/// admit new sessions to rooms on their next tick, so over a fast link the
/// first list can come back empty and the lobby would wait out the timeout.
std::thread startClient(nexilis::client::ClientAPI& client_api, nexilis::TCPClient& tcp_client,
                        std::vector<nexilis::RoomInfo>& rooms, std::atomic<bool>& ready, std::mutex& mtx)
{
    using packet = nexilis::client::Packet;
    return std::thread([&client_api, &tcp_client, &rooms, &ready, &mtx]()
    {
        const auto failed = [&]
        { return tcp_client.getProtocolStatus() == nexilis::client::ProtocolStatus::error; };
        tcp_client.start();
        if (failed())
            return;

        tcp_client.sendMessage(packet::Get::General::clientId(client_api));
        while (!client_api.isInitialized())
        {
            if (failed())
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        // Give up after about five seconds; the lobby then shows no rooms.
        for (int attempt = 0; attempt < 20; ++attempt)
        {
            if (failed())
                return;
            tcp_client.sendMessage(packet::Get::Info::rooms(client_api));
            std::promise<void> roomsPromise;
            auto roomsFuture = roomsPromise.get_future();
            client_api.waitUntilRoomsCreated(roomsPromise, 5, 50)();
            try
            {
                roomsFuture.get();
                break;
            }
            catch (const std::exception&)
            {
            }
        }

        {
            std::lock_guard<std::mutex> lock(mtx);
            for (const auto& room : client_api.getActiveRooms())
                rooms.push_back(nexilis::RoomInfo{room.getId(), room.getName()});
        }
        ready = true;
    });
}

/// Ask the OS for a TCP port that is free right now.
uint16_t findFreeTcpPort()
{
    boost::asio::io_context context;
    boost::asio::ip::tcp::acceptor acceptor(context, {boost::asio::ip::tcp::v4(), 0});
    return acceptor.local_endpoint().port();
}
}

ClientApp::ClientApp(const std::string& initialServerAddress, const std::string& initialUsername,
                     bool connectOnStart, bool previewMap, bool editMap, const std::string& mapPath,
                     nexilis::server::AuthenticationMode authenticationMode,
                     const std::string& serverPublicKeyPin, bool singlePlayer,
                     std::size_t singlePlayerBots)
    : window("nx_3D game", spear::BaseWindow::Size{820, 640}),
      camera((previewMap || editMap) ? glm::vec3(-400.0f, 3200.0f, 1800.0f) : glm::vec3(-1600.0f, 64.0f, -2600.0f),
             glm::vec3(0.f, 1.f, 0.f), (previewMap || editMap) ? -90.0f : 90.0f,
             previewMap ? -55.0f : 0.0f, nx3d::kWalkSpeed),
      scene_manager(),
      bullet_world(),
      shared_world(std::make_shared<btDiscreteDynamicsWorld>(*bullet_world.getDynamicsWorld())),
      mapFilePath(mapPath.empty() ? nx3d::projectAssetPath(nx3d::kGeneratedMapPath) : mapPath),
      editingMap(editMap),
      movement_controller(camera, shared_world.get(), nx3d::kStandingEyeHeight),
      renderer(window),
      serverAddress(initialServerAddress),
      authenticationMode(authenticationMode),
      serverPublicKeyPin(serverPublicKeyPin),
      singlePlayerBots(singlePlayerBots),
      username(initialUsername.empty() ? "username_" + std::to_string(nexilis::Util::getRandomInt(1000000, 9999999)) : chat::limitBytes(initialUsername, 64)),
      client_api(clientConfig(serverAddress, authenticationMode, serverPublicKeyPin, joinPassword)),
      tcp_client(client_api),
      udp_client(client_api)
{
    using packet = nexilis::client::Packet;
    movement_controller.setMovementModifiers(
            nx3d::kCrouchingEyeHeight, nx3d::kCrouchSpeed / nx3d::kWalkSpeed,
            nx3d::kSilentWalkSpeed / nx3d::kWalkSpeed);

    auto w_size = window.getSize();
    std::cout << "Window size x: " << w_size.x << " y: " << w_size.y << std::endl;

    renderer.init();
    renderer.setBackgroundColor(0.1f, 0.1f, 0.2f, 1.0f);
    renderer.setCamera(&camera);
    // Dust II uses fixed daylight so its shadow map stays anchored while playing.
    renderer.setSunTime(0.0f);

    descriptorPool = vk::Texture::createDescriptorPool(renderer.getDevice(), 512);
    descriptorSetLayout = vk::Texture::createDescriptorSetLayout(renderer.getDevice());

    renderer.initializeTexturedPipeline(descriptorSetLayout);
    renderer.initializeUIPipeline(descriptorSetLayout);

    // --- Textures ---
    wallnut_texture = std::make_shared<vk::STBTexture>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue());
    wallnut_texture->loadFromFile(spear::getAssetPath("wallnut.jpg"));

    niilo_texture = std::make_shared<vk::STBTexture>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue());
    niilo_texture->loadFromFile(spear::getAssetPath("niilo.jpg"));

    crosshair = std::make_unique<Crosshair>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue(),
            descriptorPool, descriptorSetLayout);
    // --- Scenes ---
    setupScenes();
    scene_manager.loadScene(lobby_scene_id);

    // --- Audio ---
    audio_system.init();
    constexpr std::array<const char*, 9> shots = {
            "ak47", "m16", "glock", "usp", "deagle", "mp5", "launcher", "awp", "shotgun"};
    for (std::size_t i = 0; i < shots.size(); ++i)
    {
        gunshot_audio[i] = std::make_unique<spear::audio::Sound>(
                audio_system, nx3d::projectAssetPath(std::string("sounds/") + shots[i] + ".wav"));
        gunshot_audio[i]->setSpatialRange(1200.0f, 2500.0f);
    }
    awp_bolt_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/awp_bolt.wav"));
    awp_bolt_audio->setSpatialRange(900.0f, 1900.0f);
    hitmarker_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/hitmarker.wav"));
    reload_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/reload.wav"));
    empty_trigger_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/empty_trigger.wav"));
    planting_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/planting.wav"));
    defusing_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/defusing.wav"));
    defusing_audio->setSpatialRange(900.0f, 2500.0f);
    bomb_beep_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/bomb_beep.wav"));
    bomb_beep_audio->setSpatialRange(900.0f, 2500.0f);
    explosion_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/explosion.wav"));
    explosion_audio->setSpatialRange(1200.0f, 3000.0f);
    for (std::size_t pack = 0; pack < audio::kVoicePacks.size(); ++pack)
        for (std::size_t cue = 0; cue < audio::kVoiceCueFiles.size(); ++cue)
            voicePackSounds[pack][cue] = std::make_unique<spear::audio::Sound>(
                    audio_system, nx3d::projectAssetPath(
                            std::string("sounds/voicepacks/") + audio::kVoicePacks[pack].id +
                            "/" + audio::kVoiceCueFiles[cue]));
    smoke_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/smoke.wav"));
    smoke_audio->setSpatialRange(900.0f, 2500.0f);
    walk_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/walk.mp3"));
    step_audio = std::make_unique<spear::audio::Sound>(
            audio_system, nx3d::projectAssetPath("sounds/step.wav"));
    applyAudioVolume();

    // --- UI ---
    std::string fontPath = nx3d::projectAssetPath("fonts/firacode/static/FiraCode-Retina.ttf");
    ui = std::make_unique<ui::Ui>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue(),
            descriptorPool, descriptorSetLayout, fontPath);

    loadSettings();
    crosshair->setSettings(crosshairSettings);

    renderer.setUIRenderer(&ui->renderer());

    if (previewMap || editMap)
    {
        currentState = State::MapPreview;
        scene_manager.loadScene(game_scene_id);
        ui->clear();
        ui->matchStatusText.setString("DUST II PREVIEW | WASD: fly | Space/C: up/down | Shift: fast | Esc: quit");
        ui->registerText(ui->matchStatusText);
        SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), !editMap);
        if (editMap) mapEditor = std::make_unique<editor::MapEditor>(*this);
    }
    else if (singlePlayer)
    {
        currentState = State::Connecting;
        ui->showMenuTexts();
        startSinglePlayer();
    }
    else if (connectOnStart)
    {
        currentState = State::Connecting;
        ui->showMenuTexts();
        connect(serverAddress);
    }
    else
    {
        currentState = State::ServerInput;
        usernameInput = username;
        ui->showServerInputTexts();
        SDL_StartTextInput(window.getSDLWindow());
    }

    // --- Event handlers ---
    eventHandler.handleKeyPressed(SDLK_ESCAPE, [this]()
                                  {
        if (currentState == State::Game)
        {
            pauseGame();
        }
        else if (currentState == State::Paused)
        {
            resumeGame();
        } });

    // "y" opens the chat input line while playing.
    eventHandler.handleKeyPressed(SDLK_Y, [this]()
                                  {
        if (currentState == State::Game && !chatActive)
            openChat(); });

    eventHandler.handleKeyPressed(SDLK_B, [this]()
                                  {
        if (currentState == State::Game && !chatActive)
            openBuyMenu(); });

    eventHandler.handleInput(SDLK_P, [this]()
                             {
        if (currentState == State::Game && ready && client_api.clientInRoom())
        {
            auto cam_pos = camera.getPosition();
            auto cam_front = camera.getFront();
            glm::vec3 spawn_pos = cam_pos + cam_front;
            auto pos = nexilis::Vector3f({spawn_pos.x, spawn_pos.y, spawn_pos.z});
            auto dim = nexilis::Vector3f({1.0f, 1.0f, 1.0f});
            tcp_client.sendMessage(
                    packet::Room::Object3D::create(client_api, pos, dim, ""));
        } });

    eventHandler.registerCallback(SDL_EVENT_QUIT, [this](const SDL_Event&)
                                  { cleanQuit(); });

    eventHandler.registerCallback(SDL_EVENT_MOUSE_MOTION, [this](const SDL_Event& event)
                                  {
                                      if (currentState == State::Game && canMovePlayer())
                                          camera.rotate(event.motion.xrel, event.motion.yrel); });

    eventHandler.registerCallback(SDL_EVENT_MOUSE_BUTTON_DOWN,
                                  [this](const SDL_Event& event)
                                  {
                                      if (currentState == State::Game && game_mode && !isMatchStarting())
                                          game_mode->handleMouseButtonDown(*this, event);
                                  });

    eventHandler.registerCallback(SDL_EVENT_MOUSE_BUTTON_UP,
                                  [this](const SDL_Event& event)
                                  {
                                      if (currentState == State::Game && game_mode)
                                          game_mode->handleMouseButtonUp(*this, event);
                                  });

    eventHandler.registerCallback(SDL_EVENT_KEY_DOWN,
                                  [this](const SDL_Event& event)
                                  {
                                      if (currentState == State::Game && game_mode &&
                                          (!isMatchStarting() || event.key.key == SDLK_TAB))
                                          game_mode->handleKeyDown(*this, event);
                                  });

    eventHandler.registerCallback(SDL_EVENT_KEY_UP,
                                  [this](const SDL_Event& event)
                                  {
                                      if (currentState == State::Game && game_mode)
                                          game_mode->handleKeyUp(*this, event);
                                  });

    eventHandler.registerCallback(SDL_EVENT_WINDOW_RESIZED, [this](const SDL_Event&)
                                  {
        window.resize();
        auto s = window.getSize();
        renderer.setViewPort(s.x, s.y); });

    renderer.setScene(scene_manager.getCurrentScene());
}

ClientApp::~ClientApp()
{
    mapEditor.reset();
    if (mapCollisionBody) shared_world->removeRigidBody(mapCollisionBody);
}

void ClientApp::setupScenes()
{
    auto lobby_objects = spear::Scene::Container{};
    auto lobby_function = [](spear::Scene::Container&) {};
    lobby_scene_id = spear::createScene(lobby_objects, lobby_function, scene_manager);
    scene_manager.getSceneById(lobby_scene_id)->setName("lobby");

    std::ifstream mapFile(mapFilePath);
    if (mapFile) mapDocument = nx3d::readMapDocument(mapFile);
    else if (editingMap && !std::filesystem::exists(mapFilePath))
        mapDocument.brushes.push_back({{0, -16, 0}, {512, 16, 512}, "paving"});
    else throw std::runtime_error("Cannot load map: " + mapFilePath);
    const auto mesh = nx3d::buildBrushMesh(mapDocument.brushes);
    mapModel = std::make_shared<BrushModel>(
            renderer.getDevice(), renderer.getPhysicalDevice(), renderer.getCommandPool(),
            renderer.getGraphicsQueue(), descriptorPool, descriptorSetLayout, mesh, mapFilePath);
    rebuildMapCollision();
    auto game_objects = spear::Scene::Container{mapModel};
    for (const auto& prop : mapDocument.props)
    {
        auto model = createMapPropModel(prop, renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue(), descriptorPool, descriptorSetLayout);
        mapProps.push_back(model); game_objects.push_back(model);
    }
    sunCube = std::make_shared<vk::Cube>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            blt::ObjectData({}, 0.0f, glm::vec3(0.0f), default_size));
    sunCube->setEmissive(true);
    game_objects.push_back(sunCube);
    auto game_function = [](spear::Scene::Container&) {};
    game_scene_id = spear::createScene(game_objects, game_function, scene_manager);
    scene_manager.getSceneById(game_scene_id)->setName("game");
}

void ClientApp::rebuildMapCollision()
{
    if (mapCollisionBody) shared_world->removeRigidBody(mapCollisionBody);
    mapCollisionBody = nullptr;
    mapBody.reset();
    mapMotion.reset();
    mapShape.reset();
    mapTriangles = std::make_unique<btTriangleMesh>();
    for (const auto& vertices : buildBrushMesh(mapDocument.brushes))
    {
        for (std::size_t i = 0; i < vertices.size(); i += 3)
        {
            const auto& a = vertices[i].position;
            const auto& b = vertices[i + 1].position;
            const auto& c = vertices[i + 2].position;
            mapTriangles->addTriangle({a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z});
        }
    }
    for (const auto& prop : mapDocument.props)
        if (prop.solid)
        {
            const auto vertices = nx3d::propCollisionVertices(prop);
            for (std::size_t i = 0; i < vertices.size(); i += 3)
            {
                const auto a = vertices[i].position, b = vertices[i+1].position, c = vertices[i+2].position;
                mapTriangles->addTriangle({a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z});
            }
        }
    if (mapTriangles->getNumTriangles() > 0)
    {
        mapShape = std::make_unique<btBvhTriangleMeshShape>(mapTriangles.get(), true);
        mapMotion = std::make_unique<btDefaultMotionState>(btTransform::getIdentity());
        btRigidBody::btRigidBodyConstructionInfo info(0.0f, mapMotion.get(), mapShape.get());
        mapBody = std::make_unique<btRigidBody>(info);
        shared_world->addRigidBody(mapBody.get());
        mapCollisionBody = mapBody.get();
    }
}

void ClientApp::rebuildMapVisuals()
{
    vkDeviceWaitIdle(renderer.getDevice());
    auto nextMap = std::make_shared<BrushModel>(
        renderer.getDevice(), renderer.getPhysicalDevice(), renderer.getCommandPool(),
        renderer.getGraphicsQueue(), descriptorPool, descriptorSetLayout,
        buildBrushMesh(mapDocument.brushes), mapFilePath);
    std::vector<std::shared_ptr<vk::OBJModel>> nextProps;
    for (const auto& prop : mapDocument.props)
        nextProps.push_back(createMapPropModel(prop, renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue(), descriptorPool, descriptorSetLayout));
    auto scene = scene_manager.getSceneById(game_scene_id);
    scene->removeObject(mapModel->getId());
    for (const auto& prop : mapProps) scene->removeObject(prop->getId());
    mapModel = std::move(nextMap); mapProps = std::move(nextProps);
    scene->addObject(mapModel);
    for (const auto& prop : mapProps) scene->addObject(prop);
    if (editingMap) rebuildMapCollision();
}

void ClientApp::loadRoomMap(const std::string& roomName)
{
    const auto nextPath = nx3d::projectAssetPath(nx3d::mapPathForRoom(roomName));
    if (mapFilePath == nextPath)
        return;
    std::ifstream file(nextPath);
    if (!file)
        throw std::runtime_error("Cannot load room map: " + nextPath);
    auto nextDocument = nx3d::readMapDocument(file);
    mapFilePath = nextPath;
    mapDocument = std::move(nextDocument);
    rebuildMapVisuals();
    rebuildMapCollision();
}

void ClientApp::clearBulletHoles()
{
    auto scene = scene_manager.getSceneById(game_scene_id);
    for (auto& [id, model] : bulletHoles)
    {
        scene->removeObject(model->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(model));
    }
    bulletHoles.clear();
    bulletHoleIds.clear();
    expiredBulletHoleId = 0;
}

void ClientApp::clearBulletHolesBefore(uint64_t firstValidId)
{
    expiredBulletHoleId = std::max(expiredBulletHoleId, firstValidId - 1);
    auto scene = scene_manager.getSceneById(game_scene_id);
    for (auto it = bulletHoles.begin(); it != bulletHoles.end();)
    {
        if (it->first >= firstValidId)
        {
            ++it;
            continue;
        }
        bulletHoleIds.erase(it->first);
        scene->removeObject(it->second->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(it->second));
        it = bulletHoles.erase(it);
    }
}

void ClientApp::addBulletHole(const nx3d::BulletHole& hole)
{
    if (hole.id <= expiredBulletHoleId || !bulletHoleIds.insert(hole.id).second)
        return;
    auto model = std::make_shared<BulletHoleModel>(
            renderer.getDevice(), renderer.getPhysicalDevice(), hole);
    scene_manager.getSceneById(game_scene_id)->addObject(model);
    bulletHoles.emplace_back(hole.id, std::move(model));
    if (bulletHoles.size() > nx3d::kMaxBulletHoles)
    {
        auto& oldest = bulletHoles.front();
        expiredBulletHoleId = std::max(expiredBulletHoleId, oldest.first);
        bulletHoleIds.erase(oldest.first);
        scene_manager.getSceneById(game_scene_id)->removeObject(oldest.second->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(oldest.second));
        bulletHoles.pop_front();
    }
}

void ClientApp::connect(const std::string& address)
{
    serverAddress = address;
    lastLocalServerPosition.reset();
    serverPlayerCountRefresh = 0.0f;
    roomRefresh = 0.0f;
    creatingRoom = false;
    creatingRoomTimeout = 0.0f;
    knownRoomIds.clear();
    rooms.clear();
    menuPopulated = false;
    teamSelectPlayers.clear();
    ui->serverPlayerCountText.setString("");
    udp_client.stop();
    tcp_client.stop();
    client_api = nexilis::client::ClientAPI(
            clientConfig(serverAddress, authenticationMode, serverPublicKeyPin, joinPassword));
    tcp_client = protocol_manager.createProtocol<nexilis::TCPClient>(client_api);
    udp_client = protocol_manager.createProtocol<nexilis::UDPClient>(client_api);

    auto start_client = startClient(client_api, tcp_client, rooms, ready, mtx);
    start_client.detach();
}

void ClientApp::startSinglePlayer()
{
    if (!localServer)
    {
        // Nexilis listens on every interface, so use fresh ports and a random
        // join password to keep others on the network out of the session.
        joinPassword = std::to_string(nexilis::Util::getRandomUint64());
        nx3d::server::HostOptions options;
        options.password = joinPassword;
        options.botsPerRoom = singlePlayerBots;
        try
        {
            nexilis::Ports::setBoostTCPPort(findFreeTcpPort());
            nexilis::Ports::setBoostTCPSessionPort(0);
            nexilis::Ports::setBoostUDPPort(0);
            localServer = std::make_unique<nx3d::server::Host>(options);
        }
        catch (const std::exception& error)
        {
            ui->statusText.setString(std::string("Could not start single player: ") + error.what());
            return;
        }
        nexilis::Ports::setBoostUDPPort(localServer->udpPort());
    }
    authenticationMode = nexilis::server::AuthenticationMode::password_protected;
    localServerConnectRetry = 3.0f;
    connect("127.0.0.1");
    ui->statusText.setString("Starting single player...");
}

void ClientApp::showLobbyRooms(int selectedIndex)
{
    roomMenu->clearItems();
    roomMenu->setPosition(glm::vec2(-0.8f, 0.3f));
    const auto activeRooms = client_api.getActiveRooms();
    for (const auto& room : rooms)
    {
        const auto active = std::find_if(activeRooms.begin(), activeRooms.end(),
                                         [&](const auto& candidate)
                                         { return candidate.getId() == room.getId(); });
        const std::string occupancy = active == activeRooms.end() ? "0/?" :
                std::to_string(active->getClients().size()) + "/" +
                std::to_string(active->getMaxSize());
        roomMenu->addItem(chat::sanitize(roomDisplayName(room.getName())) + " " + occupancy +
                          (nx3d::teamDamageEnabled(room.getName()) ? " [Team damage]" : ""));
    }
    roomMenu->addItem("New Room");
    for (int i = 0; i < std::min(selectedIndex, static_cast<int>(rooms.size())); ++i)
        roomMenu->selectNext();
    ui->statusText.setString(rooms.empty() ? "No rooms available" : "Select a room");
    ui->instructionsText.setString("Arrow keys: Navigate   |   Enter: Select   |   ESC: Quit");
}

void ClientApp::showCreateRoom()
{
    const int selected = roomMenu->getSelectedIndex();
    roomMenu->clearItems();
    roomMenu->setPosition(glm::vec2(-0.8f, -0.2f));
    roomMenu->addItem("Name: " + (newRoomName.empty() ? "[type a name]" : newRoomName));
    roomMenu->addItem(std::string("Game mode: ") +
                      (newRoomMode == nx3d::GameMode::bomb ? "Bomb" :
                       newRoomMode == nx3d::GameMode::gungame ? "Gun Game" : "Deathmatch"));
    roomMenu->addItem(std::string("Map: ") + (newRoomShipment ? "Shipment" : "Dust2"));
    roomMenu->addItem("Max players: " + std::to_string(newRoomMaxPlayers));
    if (nx3d::supportsTeamDamageOption(newRoomMode))
        roomMenu->addItem(std::string("Team damage: ") +
                          (newRoomTeamDamage ? "On" : "Off"));
    roomMenu->addItem("Create Room");
    roomMenu->addItem("Back");
    for (int i = 0; i < selected; ++i)
        roomMenu->selectNext();
    ui->statusText.setString("New Room");
    ui->instructionsText.setString("Type name   |   Up/Down: Select   |   Left/Right: Change   |   Enter: Confirm");
}

void ClientApp::joinRoom(uint64_t id, const std::string& name)
{
    for (const auto& room : client_api.getActiveRooms())
        if (room.getId() == id && room.getClients().size() >= room.getMaxSize())
        {
            ui->statusText.setString("Room is full");
            return;
        }
    selectedRoomId = id;
    lastLocalServerPosition.reset();
    selectedRoomGameMode = gameModeFromName(name);
    try
    {
        loadRoomMap(name);
    }
    catch (const std::exception& error)
    {
        ui->statusText.setString(error.what());
        return;
    }
    tcp_client.sendMessage(nexilis::client::Packet::Room::Management::join(client_api, id));
    joiningRoom = true;
    joiningRoomTimeout = 5.0f;
    ui->statusText.setString("Joining room...");
    currentState = State::Joining;
}

std::unique_ptr<gamemode::GameMode> ClientApp::makeGameMode(nx3d::GameMode gameMode)
{
    if (gameMode == nx3d::GameMode::deathmatch)
        return std::make_unique<gamemode::DeathmatchMode>();
    if (gameMode == nx3d::GameMode::bomb)
        return std::make_unique<gamemode::BombMode>();
    if (gameMode == nx3d::GameMode::gungame)
        return std::make_unique<gamemode::GunGameMode>();

    // Any gamemode without a client implementation yet falls back to
    // deathmatch so the room stays playable.
    return std::make_unique<gamemode::DeathmatchMode>();
}

void ClientApp::enterGame(const std::string& team)
{
    matchStartDeadline.reset();
    input_send_elapsed = 1.0f;
    lastLocalServerPosition.reset();
    const auto beforeSpawn = client_api.getClientPosition3D(client_api.getClientId());
    if (beforeSpawn.x != 0.0f || beforeSpawn.y != 0.0f || beforeSpawn.z != 0.0f)
        spawnSyncBaseline = glm::vec3(beforeSpawn.x, beforeSpawn.y, beforeSpawn.z);
    else
        spawnSyncBaseline.reset();
    // Wait for the server's initial spawn before accepting movement, so the
    // camera starts from the same position other clients receive.
    pendingSpawnSync = true;
    ui->showGameHudTexts();
    economyState = {};
    buyNotice.clear();
    buyErrorSeconds = 0.0f;
    ui->moneyText.setString("$800  |  B: Buy");
    ui->hideBuyMenu();
    renderer.setUIRenderer(&ui->renderer());
    scene_manager.loadScene(game_scene_id);
    renderer.setScene(scene_manager.getCurrentScene());
    SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), true);
    currentState = State::Game;

    if (!game_mode)
        game_mode = makeGameMode(selectedRoomGameMode);
    game_mode->onEnter(*this, team);
}

bool ClientApp::canMovePlayer() const
{
    return game_mode && game_mode->canMove() && !pendingSpawnSync && !isMatchStarting();
}

void ClientApp::updateMatchStartDisplay()
{
    const bool showCountdown = isMatchStarting() &&
                               scene_manager.getCurrentScene()->getId() == game_scene_id;
    float remaining = 0.0f;
    if (showCountdown)
    {
        const auto timeLeft = *matchStartDeadline - std::chrono::steady_clock::now();
        remaining = std::clamp(std::chrono::duration<float>(timeLeft).count(),
                               0.0f, nx3d::match_start::kSeconds);
    }
    renderer.setSaturation(1.0f - remaining / nx3d::match_start::kSeconds);
    ui->setMatchStartCountdown(showCountdown && currentState == State::Game
                                       ? static_cast<int>(std::ceil(remaining)) : -1);
}

void ClientApp::changeVolume(float delta)
{
    audioVolume = std::clamp(audioVolume + delta, 0.0f, 1.0f);
    applyAudioVolume();
}

void ClientApp::applyAudioVolume()
{
    for (std::size_t i = 0; i < gunshot_audio.size(); ++i)
        if (gunshot_audio[i])
            gunshot_audio[i]->setVolume((i >= 7 ? 1.0f : 0.8f) * std::sqrt(audioVolume));
    if (awp_bolt_audio)
        awp_bolt_audio->setVolume(0.7f * std::sqrt(audioVolume));
    if (hitmarker_audio)
        hitmarker_audio->setVolume(audioVolume);
    if (reload_audio)
        reload_audio->setVolume(audioVolume);
    if (empty_trigger_audio)
        empty_trigger_audio->setVolume(audioVolume);
    if (planting_audio)
        planting_audio->setVolume(audioVolume);
    if (defusing_audio)
        defusing_audio->setVolume(0.45f * audioVolume);
    if (bomb_beep_audio)
        bomb_beep_audio->setVolume(0.6f * std::sqrt(audioVolume));
    if (explosion_audio)
        explosion_audio->setVolume(std::min(1.0f, 2.5f * std::sqrt(audioVolume)));
    for (auto& pack : voicePackSounds)
        for (auto& sound : pack)
            if (sound) sound->setVolume(0.8f * std::sqrt(audioVolume));
    if (smoke_audio)
        smoke_audio->setVolume(0.75f * std::sqrt(audioVolume));
    if (walk_audio)
        walk_audio->setVolume(audioVolume);
    if (step_audio)
        step_audio->setVolume(audioVolume);
}

void ClientApp::playVoiceCue(audio::VoiceCue cue)
{
    const auto index = static_cast<std::size_t>(cue);
    if (index < voicePackSounds[voicePackIndex].size())
        if (auto& sound = voicePackSounds[voicePackIndex][index])
            sound->play();
}

spear::audio::Sound* ClientApp::gunshotSound(uint8_t sound)
{
    if (sound == audio::kSoundShoot) sound = audio::kSoundAk47;
    if (sound == audio::kSoundLauncher) return gunshot_audio[6].get();
    if (sound == audio::kSoundAwp) return gunshot_audio[7].get();
    if (sound == audio::kSoundShotgun) return gunshot_audio[8].get();
    if (sound < audio::kSoundAk47 || sound > audio::kSoundMp5) return nullptr;
    return gunshot_audio[sound - audio::kSoundAk47].get();
}

void ClientApp::pauseGame()
{
    if (currentState == State::Game)
    {
        if (game_mode)
        {
            SDL_Event release{};
            release.type = SDL_EVENT_MOUSE_BUTTON_UP;
            release.button.button = SDL_BUTTON_RIGHT;
            game_mode->handleMouseButtonUp(*this, release);
        }
        currentState = State::Paused;
        eventHandler.clearMovementKeys();
        quitHovered = false;
        ctTeamHovered = false;
        tTeamHovered = false;
        settingsHovered = false;
        SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), false);
        ui->pauseTitle.setString("PAUSED");
        const bool teamChoice = selectedRoomGameMode != nx3d::GameMode::gungame;
        ui->pauseTeamTitle.setString(teamChoice ? "CHANGE TEAM" : "");
        ui->pauseCTText.setString(teamChoice ? "COUNTER TERRORIST" : "");
        ui->pauseTText.setString(teamChoice ? "TERRORIST" : "");
        ui->pauseQuitText.setString("[ QUIT GAME ]");
        ui->pauseSettingsText.setString("[ SETTINGS ]");
        ui->pauseInstructions.setString("ESC: Resume   |   Click a button");
    }
}

void ClientApp::resumeGame()
{
    if (currentState == State::Paused)
    {
        currentState = State::Game;
        quitHovered = false;
        ctTeamHovered = false;
        tTeamHovered = false;
        settingsHovered = false;
        SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), true);
        ui->pauseTitle.setString("");
        ui->pauseTeamTitle.setString("");
        ui->pauseCTText.setString("");
        ui->pauseTText.setString("");
        ui->pauseQuitText.setString("");
        ui->pauseSettingsText.setString("");
        ui->pauseInstructions.setString("");
    }
}

void ClientApp::openSettings()
{
    if (currentState != State::Paused) return;
    currentState = State::Settings;
    crosshairEditor = false;
    crosshairDraggingRow = -1;
    ui->pauseTitle.setString("");
    ui->pauseTeamTitle.setString("");
    ui->pauseCTText.setString("");
    ui->pauseTText.setString("");
    ui->pauseSettingsText.setString("");
    ui->pauseQuitText.setString("");
    ui->pauseInstructions.setString("");
    refreshSettings();
}

void ClientApp::closeSettings()
{
    if (currentState != State::Settings) return;
    if (crosshairEditor)
    {
        crosshairEditor = false;
        crosshairDraggingRow = -1;
        ui->hideSettings();
        refreshSettings();
        return;
    }
    ui->hideSettings();
    currentState = State::Paused;
    ui->pauseTitle.setString("PAUSED");
    const bool teamChoice = selectedRoomGameMode != nx3d::GameMode::gungame;
    ui->pauseTeamTitle.setString(teamChoice ? "CHANGE TEAM" : "");
    ui->pauseCTText.setString(teamChoice ? "COUNTER TERRORIST" : "");
    ui->pauseTText.setString(teamChoice ? "TERRORIST" : "");
    ui->pauseSettingsText.setString("[ SETTINGS ]");
    ui->pauseQuitText.setString("[ QUIT GAME ]");
    ui->pauseInstructions.setString("ESC: Resume   |   Click a button");
}

void ClientApp::refreshSettings()
{
    if (crosshairEditor)
    {
        auto decimal = [](float value)
        {
            std::ostringstream text;
            text << std::fixed << std::setprecision(1) << value;
            return text.str();
        };
        std::string preset = "Custom";
        for (int i = 0; i < static_cast<int>(kCrosshairPresets.size()); ++i)
            if (crosshairSettings == crosshairPreset(i))
            {
                preset = kCrosshairPresets[i];
                crosshairPresetIndex = i;
            }
        const auto& c = crosshairSettings;
        std::array<float, ui::Ui::kCrosshairRowCount> sliders;
        sliders.fill(-1.0f);
        sliders[2] = c.length / 10.0f;
        sliders[3] = (c.thickness - 0.1f) / 4.9f;
        sliders[4] = (c.gap + 5.0f) / 25.0f;
        sliders[8] = (c.outlineThickness - 0.1f) / 2.9f;
        sliders[9] = c.red / 255.0f;
        sliders[10] = c.green / 255.0f;
        sliders[11] = c.blue / 255.0f;
        sliders[12] = c.alpha / 255.0f;
        ui->showCrosshairSettings({{
            preset, c.dynamic ? "Classic dynamic" : "Classic static",
            decimal(c.length), decimal(c.thickness), decimal(c.gap),
            c.dot ? "Yes" : "No", c.tStyle ? "Yes" : "No", c.outline ? "Yes" : "No",
            decimal(c.outlineThickness), std::to_string(c.red), std::to_string(c.green),
            std::to_string(c.blue), std::to_string(c.alpha),
            crosshairBackground == 0 ? "Dust" : crosshairBackground == 1 ? "Dark" : "Light",
            "[ RESET ]"
        }}, sliders, crosshairRow, crosshairBackground);
        return;
    }
    const auto& resolution = kResolutions[resolutionIndex];
    const int cap = kFpsCaps[fpsCapIndex];
    ui->showSettings({{
            std::to_string(resolution.x) + " x " + std::to_string(resolution.y),
            fullscreen ? "Fullscreen" : "Windowed",
            std::to_string(static_cast<int>(camera.getFov())),
            std::to_string(static_cast<int>(std::lround(audioVolume * 100.0f))) + "%",
            cap ? std::to_string(cap) : "Unlimited",
            graphicsDetail == 0 ? "Low" : graphicsDetail == 1 ? "Medium" : "High",
            std::to_string(static_cast<int>(std::lround(camera.getMouseSensitivity() * 100.0f))) + "%",
            showFps ? "On" : "Off",
            audio::kVoicePacks[voicePackIndex].name,
            "[ EDIT ]"
    }}, settingsRow);
}

void ClientApp::changeSetting(int row, int direction)
{
    if (direction == 0) return;
    switch (row)
    {
    case 0:
    {
        const int next = std::clamp(resolutionIndex + direction, 0, static_cast<int>(kResolutions.size()) - 1);
        if (next != resolutionIndex)
        {
            const auto& size = kResolutions[next];
            if (SDL_SetWindowSize(window.getSDLWindow(), size.x, size.y))
            {
                resolutionIndex = next;
                window.resize();
                renderer.setViewPort(size.x, size.y);
            }
        }
        break;
    }
    case 1:
        if (SDL_SetWindowFullscreen(window.getSDLWindow(), !fullscreen))
        {
            fullscreen = !fullscreen;
            window.resize();
        }
        break;
    case 2: camera.setFov(camera.getFov() + direction * 5.0f); break;
    case 3: changeVolume(direction * 0.05f); break;
    case 4: fpsCapIndex = std::clamp(fpsCapIndex + direction, 0, static_cast<int>(kFpsCaps.size()) - 1); break;
    case 5: graphicsDetail = std::clamp(graphicsDetail + direction, 0, 2); break;
    case 6: camera.setMouseSensitivity(camera.getMouseSensitivity() + direction * 0.02f); break;
    case 7:
        showFps = !showFps;
        if (!showFps) ui->fpsText.setString("");
        break;
    case 8:
    {
        const auto next = std::clamp(static_cast<int>(voicePackIndex) + direction,
                                     0, static_cast<int>(audio::kVoicePacks.size()) - 1);
        if (static_cast<std::size_t>(next) != voicePackIndex)
        {
            for (auto& sound : voicePackSounds[voicePackIndex])
                if (sound) sound->stop();
            voicePackIndex = static_cast<std::size_t>(next);
            playVoiceCue(audio::VoiceCue::terroristsWin);
        }
        break;
    }
    case 9:
        crosshairEditor = true;
        crosshairDraggingRow = -1;
        ui->hideSettings();
        break;
    default: break;
    }
    refreshSettings();
    saveSettings();
}

void ClientApp::changeCrosshairSetting(int row, int direction)
{
    if (!direction) return;
    auto& c = crosshairSettings;
    switch (row)
    {
    case 0:
        crosshairPresetIndex = (crosshairPresetIndex + direction + static_cast<int>(kCrosshairPresets.size()))
                            % static_cast<int>(kCrosshairPresets.size());
        c = crosshairPreset(crosshairPresetIndex);
        break;
    case 1: c.dynamic = !c.dynamic; break;
    case 2: c.length += direction * 0.1f; break;
    case 3: c.thickness += direction * 0.1f; break;
    case 4: c.gap += direction * 0.1f; break;
    case 5: c.dot = !c.dot; break;
    case 6: c.tStyle = !c.tStyle; break;
    case 7: c.outline = !c.outline; break;
    case 8: c.outlineThickness += direction * 0.1f; break;
    case 9: c.red += direction; break;
    case 10: c.green += direction; break;
    case 11: c.blue += direction; break;
    case 12: c.alpha += direction; break;
    case 13: crosshairBackground = (crosshairBackground + direction + 3) % 3; break;
    case 14: c = CrosshairSettings{}; crosshairPresetIndex = 0; break;
    default: return;
    }
    // Quantize floats to keep preset matching and displayed values stable.
    c.length = std::round(c.length * 10) / 10;
    c.thickness = std::round(c.thickness * 10) / 10;
    c.gap = std::round(c.gap * 10) / 10;
    c.outlineThickness = std::round(c.outlineThickness * 10) / 10;
    c.sanitize();
    crosshair->setSettings(c);
    refreshSettings();
    saveSettings();
}

void ClientApp::dragCrosshairSlider(int row, float x)
{
    const float amount = std::clamp((x + 0.27f) / 0.40f, 0.0f, 1.0f);
    auto& c = crosshairSettings;
    auto tenth = [](float value) { return std::round(value * 10) / 10; };
    switch (row)
    {
    case 2: c.length = tenth(amount * 10); break;
    case 3: c.thickness = tenth(0.1f + amount * 4.9f); break;
    case 4: c.gap = tenth(-5 + amount * 25); break;
    case 8: c.outlineThickness = tenth(0.1f + amount * 2.9f); break;
    case 9: c.red = std::lround(amount * 255); break;
    case 10: c.green = std::lround(amount * 255); break;
    case 11: c.blue = std::lround(amount * 255); break;
    case 12: c.alpha = std::lround(amount * 255); break;
    default: return;
    }
    c.sanitize();
    crosshair->setSettings(c);
    refreshSettings();
    saveSettings();
}

void ClientApp::loadSettings()
{
    const std::string path = settingsPath();
    if (path.empty()) return;
    std::ifstream file(path);
    int resolution = 0, full = 0, cap = 2, detail = 2, fps = 0;
    float fov = 45.0f, volume = 0.1f, sensitivity = 0.1f;
    if (!(file >> resolution >> full >> fov >> volume >> cap >> detail >> sensitivity >> fps))
        return;
    resolutionIndex = std::clamp(resolution, 0, static_cast<int>(kResolutions.size()) - 1);
    fpsCapIndex = std::clamp(cap, 0, static_cast<int>(kFpsCaps.size()) - 1);
    graphicsDetail = std::clamp(detail, 0, 2);
    showFps = fps != 0;
    camera.setFov(fov);
    camera.setMouseSensitivity(sensitivity);
    audioVolume = std::clamp(volume, 0.0f, 1.0f);
    applyAudioVolume();
    std::string voicePackId;
    if (file >> voicePackId)
        for (std::size_t i = 0; i < audio::kVoicePacks.size(); ++i)
            if (voicePackId == audio::kVoicePacks[i].id)
                voicePackIndex = i;
    readCrosshairSettings(file, crosshairSettings);
    const auto& size = kResolutions[resolutionIndex];
    SDL_SetWindowSize(window.getSDLWindow(), size.x, size.y);
    fullscreen = full != 0 && SDL_SetWindowFullscreen(window.getSDLWindow(), true);
    window.resize();
}

void ClientApp::saveSettings() const
{
    const std::string path = settingsPath();
    if (path.empty()) return;
    std::ofstream file(path);
    if (!file) return;
    file << resolutionIndex << ' ' << (fullscreen ? 1 : 0) << ' '
         << camera.getFov() << ' ' << audioVolume << ' ' << fpsCapIndex << ' '
         << graphicsDetail << ' ' << camera.getMouseSensitivity() << ' '
         << (showFps ? 1 : 0) << ' ' << audio::kVoicePacks[voicePackIndex].id << '\n';
    writeCrosshairSettings(file, crosshairSettings);
}

void ClientApp::openBuyMenu()
{
    if (currentState != State::Game || !game_mode || !game_mode->canBuy() || isMatchStarting())
        return;
    const std::string ownTeam = ui->teamDisplayText.getString();
    const auto pos = camera.getPosition();
    if (!nx3d::economy::inBuyZone(ownTeam, pos.x, pos.y, pos.z,
                                  nx3d::isShipmentMap(mapFilePath)))
    {
        buyError = "Buy only in your team spawn";
        buyErrorSeconds = 2.0f;
        ui->matchStatusText.setString(buyError);
        return;
    }
    SDL_Event release{};
    release.type = SDL_EVENT_MOUSE_BUTTON_UP;
    release.button.button = SDL_BUTTON_LEFT;
    game_mode->handleMouseButtonUp(*this, release);
    release.button.button = SDL_BUTTON_RIGHT;
    game_mode->handleMouseButtonUp(*this, release);
    currentState = State::Buy;
    buyNotice.clear();
    buyErrorSeconds = 0.0f;
    eventHandler.clearMovementKeys();
    SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), false);
    ui->showBuyMenu(buyStyle, economyState, ownTeam, buyNotice,
                    selectedRoomGameMode == nx3d::GameMode::bomb);
}

void ClientApp::closeBuyMenu()
{
    if (currentState != State::Buy)
        return;
    currentState = State::Game;
    ui->hideBuyMenu();
    eventHandler.clearMovementKeys();
    SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), true);
}

void ClientApp::openChat()
{
    if (chatActive || currentState != State::Game)
        return;

    chatActive = true;
    chatInput.clear();
    lastChatDisplay.clear();
    ui->setChatInput("");
    SDL_StartTextInput(window.getSDLWindow());
    SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), false);
    // Release any movement keys held when the chat opened, so the character
    // doesn't keep walking once keyboard control is handed back to the game.
    eventHandler.clearMovementKeys();
    // Keep the window up while the player types.
    chatVisibleTimer = std::max(chatVisibleTimer, kChatDisplaySeconds);
}

void ClientApp::closeChat(bool send)
{
    if (!chatActive)
        return;

    if (send && !chatInput.empty() && ready && client_api.clientInRoom())
    {
        // Broadcasts are relayed to everyone in the room, including the
        // sender, so our own message comes back and shows up (with our own
        // username) like everyone else's.
        tcp_client.sendMessage(
                nexilis::client::Packet::Room::Communicate::broadcast(client_api, chatInput));
    }

    chatActive = false;
    chatInput.clear();
    lastChatDisplay.clear();
    ui->setChatInput("");
    SDL_StopTextInput(window.getSDLWindow());
    SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), true);
    eventHandler.clearMovementKeys();
}

void ClientApp::updateChatMessages()
{
    const auto room_id = client_api.clientRoomId();
    if (chatRoomId != room_id)
    {
        clearBulletHoles();
        ui->killFeed().clear();
        matchStartDeadline.reset();
        chatRoomId = room_id;
        chatMessagesConsumed = 0;
        chatMessages.clear();
    }

    for (const auto& event : client_api.consumeServerRoomEvents())
    {
        if (event.room_id != room_id || !event.payload.is_string())
            continue;
        const std::string payload(event.payload.as_string());
        if (event.event == "gungame_result")
        {
            nx3d::gungame::Result result;
            if (game_mode && nx3d::gungame::decodeResult(payload, result))
                game_mode->onGunGameResult(*this, result);
        }
        else if (event.event == "gungame_countdown")
        {
            int seconds = 0;
            if (game_mode && nx3d::gungame::decodeCountdown(payload, seconds))
                game_mode->onGunGameCountdown(*this, seconds);
        }
        else if (event.event == nx3d::match_start::kEvent)
        {
            int milliseconds = 0;
            if (!nx3d::match_start::decode(payload, milliseconds))
                continue;
            if (milliseconds == 0)
                matchStartDeadline.reset();
            else
            {
                matchStartDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
                eventHandler.clearMovementKeys();
                if (currentState == State::Buy)
                    closeBuyMenu();
            }
        }
        else if (event.event == "grenade")
        {
            nx3d::economy::GrenadeThrow grenade;
            if (game_mode && nx3d::economy::decodeGrenade(payload, grenade))
                game_mode->onGrenadeThrown(*this, grenade);
        }
        else if (event.event == "launcher")
        {
            nx3d::economy::LauncherProjectile projectile;
            if (game_mode && nx3d::economy::decodeLauncher(payload, projectile))
                game_mode->onLauncherFired(*this, projectile);
        }
        else if (event.event == nx3d::kill_feed::kEvent)
        {
            nx3d::kill_feed::Entry entry;
            if (nx3d::kill_feed::decode(payload, entry))
                ui->killFeed().add(std::move(entry), client_api.getClientId());
        }
        else if (event.event == "bullet_hole")
        {
            nx3d::BulletHole hole;
            if (nx3d::decodeBulletHole(payload, hole))
                addBulletHole(hole);
        }
        else if (event.event == "bullet_holes_clear")
        {
            uint64_t firstValidId = 0;
            if (nx3d::decodeBulletHoleReset(payload, firstValidId))
                clearBulletHolesBefore(firstValidId);
        }
        else if (event.event == "economy")
        {
            nx3d::economy::Snapshot state;
            if (!nx3d::economy::decode(payload, state))
                continue;
            economyState = std::move(state);
            ui->moneyText.setString("$" + std::to_string(economyState.money) + "  |  B: Buy" +
                                   (economyState.objects.count("defuse_kit") > 0 ? "  |  KIT" : ""));
            if (game_mode)
                game_mode->onEconomySnapshot(*this, economyState);
            buyNotice = economyState.notice;
            if (currentState == State::Buy && game_mode)
                ui->showBuyMenu(buyStyle, economyState,
                                ui->teamDisplayText.getString(), buyNotice,
                                selectedRoomGameMode == nx3d::GameMode::bomb);
        }
    }

    // Snapshot the rooms under their mutex (same pattern as the nexilis
    // messaging example) and consume any messages we have not shown yet.
    for (const auto& room : client_api.getActiveRooms())
    {
        if (room.getId() != room_id)
            continue;

        const auto& messages = room.getMessages();
        const auto count = messages.size();
        for (; chatMessagesConsumed < count; ++chatMessagesConsumed)
        {
            const auto& message = messages[chatMessagesConsumed];
            const auto* sender = message.getClient();
            const std::string name = sender ? sender->getUsername() : std::string("unknown");

            chatMessages.push_back(
                    {name, chat::truncate(message.getPayload(), chat::kMaxMessageCharacters)});
            if (static_cast<int>(chatMessages.size()) > kChatMaxLines)
                chatMessages.erase(chatMessages.begin());

            // A fresh message brings the window back up.
            chatVisibleTimer = kChatDisplaySeconds;
        }
        break;
    }
}

void ClientApp::updateTeamSelectRoster()
{
    for (auto& event : client_api.consumeLeaderboardEvents())
        for (auto& entry : event.entries)
            ui::mergeLeaderboardEntry(teamSelectPlayers,
                    {entry.id, entry.username, entry.team, entry.kills, entry.deaths});

    std::vector<ui::LeaderboardEntry> players;
    for (const auto& room : client_api.getActiveRooms())
    {
        if (room.getId() != selectedRoomId)
            continue;
        for (const auto& client : room.getClients())
        {
            const auto it = teamSelectPlayers.find(client.getId());
            if (it != teamSelectPlayers.end())
                players.push_back(it->second);
        }
        break;
    }
    ui->setTeamRoster(players);
}

void ClientApp::updateChatWindow(float delta_time)
{
    if (!chatActive)
    {
        chatVisibleTimer -= delta_time;
        if (chatVisibleTimer < 0.0f)
            chatVisibleTimer = 0.0f;
    }

    const bool visible = chatActive || chatVisibleTimer > 0.0f;
    ui->setChatVisible(visible);

    if (!visible)
    {
        ui->clearChatRows();
        return;
    }

    // Wrap messages into visual lines, then retain the newest lines that fit.
    std::vector<std::string> lines;
    for (const auto& message : chatMessages)
    {
        auto wrapped = chat::wrapMessage(message.username, message.payload);
        lines.insert(lines.end(), wrapped.begin(), wrapped.end());
    }
    if (lines.size() > static_cast<std::size_t>(kChatMaxLines))
        lines.erase(lines.begin(), lines.end() - kChatMaxLines);

    for (int i = 0; i < kChatMaxLines; ++i)
    {
        if (i < static_cast<int>(lines.size()))
            ui->setChatLine(i, lines[i]);
        else
            ui->setChatLine(i, "");
    }
}

void ClientApp::cleanQuit()
{
    SDL_SetWindowRelativeMouseMode(window.getSDLWindow(), false);
    if (client_api.clientInRoom())
    {
        tcp_client.sendMessage(nexilis::client::Packet::Room::Management::leave(client_api));
    }
    udp_client.stop();
    tcp_client.stop();
    localServer.reset();
    vkDestroyDescriptorSetLayout(renderer.getDevice(), descriptorSetLayout, nullptr);
    vkDestroyDescriptorPool(renderer.getDevice(), descriptorPool, nullptr);
    exit(0);
}

void ClientApp::run()
{
    using packet = nexilis::client::Packet;

    while (true)
    {
        const Uint64 frameStart = SDL_GetTicksNS();
        pendingDestroy[frameCount % 3].clear();
        frameCount++;

        float delta_time = time_interface.getDeltaTime();
        time_interface.updateFromMain(delta_time);
        crosshairPreviewSpread *= std::exp(-delta_time * 10.0f);
        if (showFps && (currentState == State::Game || currentState == State::Buy))
        {
            fpsDisplayTimer += delta_time;
            ++fpsDisplayFrames;
            if (fpsDisplayTimer >= 0.5f)
            {
                ui->fpsText.setString("FPS: " + std::to_string(
                        static_cast<int>(std::lround(fpsDisplayFrames / fpsDisplayTimer))));
                fpsDisplayTimer = 0.0f;
                fpsDisplayFrames = 0;
            }
        }

        // Recycle finished gunshot sounds.
        audio_system.update();

        // --- State machine ---
        if (currentState == State::Connecting && localServer && localServerConnectRetry > 0.0f &&
            tcp_client.getProtocolStatus() == nexilis::client::ProtocolStatus::error)
        {
            // The local server listens on its own thread; retry until it accepts.
            localServerConnectRetry -= delta_time;
            if (localServerConnectRetry <= 0.0f)
                ui->statusText.setString("Could not connect to the single player server.");
            else
                connect("127.0.0.1");
        }
        else if (currentState == State::Connecting &&
                 tcp_client.getProtocolStatus() == nexilis::client::ProtocolStatus::error)
            ui->statusText.setString("Connection failed. Check the server address and TCP port settings.");

        if (currentState == State::Connecting && ready && !menuPopulated)
        {
            tcp_client.sendMessage(packet::Set::General::username(client_api, username));

            std::lock_guard<std::mutex> lock(mtx);
            roomMenu = &ui->createRoomMenu();
            roomMenu->setPosition(glm::vec2(-0.8f, 0.3f));
            roomMenu->setSpacing(40.0f);
            showLobbyRooms();
            menuPopulated = true;
            currentState = State::Lobby;
            // The token arrives with the client_id reply over TCP. Start
            // gameplay UDP only after that; movement uses the established TCP
            // session so missed datagrams cannot leave server input stale.
            udp_client.start();
        }

        if (ready && (currentState == State::Lobby || currentState == State::CreateRoom))
        {
            if (creatingRoom)
            {
                creatingRoomTimeout -= delta_time;
                if (creatingRoomTimeout <= 0.0f)
                {
                    creatingRoom = false;
                    ui->statusText.setString("Room creation failed or timed out");
                }
            }
            roomRefresh -= delta_time;
            if (roomRefresh <= 0.0f)
            {
                tcp_client.sendMessage(packet::Get::Info::rooms(client_api));
                roomRefresh = 2.0f;
            }
            auto activeRooms = client_api.getActiveRooms();
            std::vector<nexilis::RoomInfo> updated;
            std::vector<std::pair<std::size_t, std::size_t>> updatedCounts;
            updated.reserve(activeRooms.size());
            updatedCounts.reserve(activeRooms.size());
            for (const auto& room : activeRooms)
            {
                updated.emplace_back(room.getId(), room.getName());
                updatedCounts.emplace_back(room.getClients().size(), room.getMaxSize());
                if (creatingRoom && room.getCreatorId() == client_api.getClientId() &&
                    !knownRoomIds.contains(room.getId()))
                {
                    creatingRoom = false;
                    joinRoom(room.getId(), room.getName());
                }
            }
            if (currentState == State::Lobby && !creatingRoom &&
                (updatedCounts != roomPlayerCounts || updated.size() != rooms.size() ||
                 !std::equal(updated.begin(), updated.end(), rooms.begin(), rooms.end(),
                             [](const auto& a, const auto& b)
                             { return a.getId() == b.getId() && a.getName() == b.getName(); })))
            {
                int selectedIndex = roomMenu->getSelectedIndex();
                if (selectedIndex == static_cast<int>(rooms.size()))
                    selectedIndex = static_cast<int>(updated.size());
                else if (selectedIndex >= 0 && selectedIndex < static_cast<int>(rooms.size()))
                {
                    const auto selectedRoomId = rooms[selectedIndex].getId();
                    const auto selected = std::find_if(updated.begin(), updated.end(),
                                                       [selectedRoomId](const auto& room)
                                                       { return room.getId() == selectedRoomId; });
                    selectedIndex = selected == updated.end() ? 0 :
                            static_cast<int>(std::distance(updated.begin(), selected));
                }
                rooms = std::move(updated);
                roomPlayerCounts = std::move(updatedCounts);
                showLobbyRooms(selectedIndex);
            }
        }

        if (ready && currentState != State::ServerInput)
        {
            serverPlayerCountRefresh -= delta_time;
            if (serverPlayerCountRefresh <= 0.0f)
            {
                tcp_client.sendMessage(packet::Get::Info::clients(client_api));
                serverPlayerCountRefresh = 2.0f;
            }
            const auto count = client_api.getServerClientCount();
            const std::string label = count ? "Players: " + std::to_string(count)
                                            : "Players: ...";
            if (ui->serverPlayerCountText.getString() != label)
                ui->serverPlayerCountText.setString(label);
        }

        if (currentState == State::Joining && client_api.clientInRoom())
        {
            joiningRoom = false;
            teamSelectPlayers.clear();
            if (selectedRoomGameMode == nx3d::GameMode::gungame)
                enterGame("");
            else
            {
                ui->showTeamSelectTexts();
                renderer.setUIRenderer(&ui->renderer());
                currentState = State::TeamSelect;
            }
        }
        else if (currentState == State::Joining)
        {
            joiningRoomTimeout -= delta_time;
            if (joiningRoomTimeout <= 0.0f)
            {
                joiningRoom = false;
                currentState = State::Lobby;
                showLobbyRooms();
                ui->statusText.setString("Could not join room");
            }
        }

        if (currentState == State::TeamSelect)
            updateTeamSelectRoster();

        if (ready && client_api.clientInRoom() &&
            (currentState == State::Game || currentState == State::Buy ||
             currentState == State::Paused || currentState == State::Settings))
            updateChatMessages();

        // --- Event handling ---
        if (currentState == State::MapPreview && mapEditor)
        {
            SDL_Event event;
            while (input.pollEvent(event))
                if (mapEditor->handle(event)) cleanQuit();
            mapEditor->update(delta_time);
        }
        else if (currentState == State::MapPreview)
        {
            SDL_Event event;
            while (input.pollEvent(event))
            {
                if (event.type == SDL_EVENT_QUIT ||
                    (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE))
                    cleanQuit();
                else if (event.type == SDL_EVENT_MOUSE_MOTION)
                    camera.rotate(event.motion.xrel, event.motion.yrel);
                else if (event.type == SDL_EVENT_WINDOW_RESIZED)
                {
                    window.resize();
                    const auto size = window.getSize();
                    renderer.setViewPort(size.x, size.y);
                }
            }
            const auto* keys = SDL_GetKeyboardState(nullptr);
            const float dt = delta_time * (keys[SDL_SCANCODE_LSHIFT] ? 4.0f : 1.0f);
            if (keys[SDL_SCANCODE_W]) camera.moveForward(dt);
            if (keys[SDL_SCANCODE_S]) camera.moveBackward(dt);
            if (keys[SDL_SCANCODE_A]) camera.moveLeft(dt);
            if (keys[SDL_SCANCODE_D]) camera.moveRight(dt);
            if (keys[SDL_SCANCODE_SPACE]) camera.moveUp(dt);
            if (keys[SDL_SCANCODE_C]) camera.moveDown(dt);
        }
        else if (currentState == State::ServerInput)
        {
            SDL_Event event;
            while (input.pollEvent(event))
            {
                if (event.type == SDL_EVENT_QUIT)
                {
                    cleanQuit();
                }
                if (event.type == SDL_EVENT_KEY_DOWN)
                {
                    if (event.key.key == SDLK_ESCAPE)
                    {
                        cleanQuit();
                    }
                    else if (event.key.key == SDLK_TAB)
                    {
                        activeTextInputField = (activeTextInputField + 1) % 2;
                    }
                    else if (event.key.key == SDLK_F2)
                    {
                        if (!usernameInput.empty())
                            username = usernameInput;
                        ui->showMenuTexts();
                        currentState = State::Connecting;
                        startSinglePlayer();
                    }
                    else if (event.key.key == SDLK_BACKSPACE)
                    {
                        if (activeTextInputField == 0 && !serverAddressInput.empty())
                        {
                            serverInputCleared = true;
                            chat::popBack(serverAddressInput);
                        }
                        else if (activeTextInputField == 1 && !usernameInput.empty())
                        {
                            usernameInputCleared = true;
                            chat::popBack(usernameInput);
                        }
                    }
                    else if (event.key.key == SDLK_RETURN)
                    {
                        std::string address = serverAddressInput.empty() ? "127.0.0.1" : serverAddressInput;
                        connect(address);
                        if (!usernameInput.empty())
                            username = usernameInput;
                        ui->showMenuTexts();
                        currentState = State::Connecting;
                    }
                }
                if (event.type == SDL_EVENT_TEXT_INPUT)
                {
                    if (activeTextInputField == 0)
                    {
                        if (!serverInputCleared)
                        {
                            serverAddressInput.clear();
                            serverInputCleared = true;
                        }
                        chat::appendWithinByteLimit(serverAddressInput, event.text.text, 255);
                    }
                    else
                    {
                        if (!usernameInputCleared)
                        {
                            usernameInput.clear();
                            usernameInputCleared = true;
                        }
                        chat::appendWithinByteLimit(usernameInput, event.text.text, 64);
                    }
                }
            }

            // Blinking cursor - only update when the displayed text changes
            // to avoid re-allocating a descriptor set on every frame.
            auto cursorText = [&](const std::string& text, bool activeField)
            {
                if (!activeField)
                    return text;
                return ((frameCount / 30) % 2 == 0) ? text + "|" : text + " ";
            };
            std::string serverDisplay = cursorText(serverAddressInput, activeTextInputField == 0);
            std::string usernameDisplay = cursorText(usernameInput, activeTextInputField == 1);
            if (serverDisplay != lastServerDisplay)
            {
                lastServerDisplay = serverDisplay;
                ui->serverAddressText.setString(serverDisplay);
            }
            if (usernameDisplay != lastUsernameDisplay)
            {
                lastUsernameDisplay = usernameDisplay;
                ui->usernameInputText.setString(usernameDisplay);
            }
        }
        else if (currentState == State::Lobby || currentState == State::CreateRoom || currentState == State::Connecting ||
                 currentState == State::TeamSelect)
        {
            SDL_Event event;
            while (input.pollEvent(event))
            {
                if (event.type == SDL_EVENT_QUIT)
                {
                    cleanQuit();
                }
                if (event.type == SDL_EVENT_KEY_DOWN)
                {
                    if (event.key.key == SDLK_ESCAPE && currentState == State::CreateRoom)
                    {
                        SDL_StopTextInput(window.getSDLWindow());
                        currentState = State::Lobby;
                        showLobbyRooms();
                    }
                    else if (event.key.key == SDLK_ESCAPE)
                    {
                        cleanQuit();
                    }
                    if (currentState == State::CreateRoom && roomMenu)
                    {
                        const int row = roomMenu->getSelectedIndex();
                        if (event.key.key == SDLK_UP) roomMenu->selectNext();
                        else if (event.key.key == SDLK_DOWN) roomMenu->selectPrevious();
                        else if (event.key.key == SDLK_BACKSPACE && row == 0 && !newRoomName.empty())
                        {
                            chat::popBack(newRoomName);
                            showCreateRoom();
                        }
                        else if (event.key.key == SDLK_LEFT || event.key.key == SDLK_RIGHT ||
                                 event.key.key == SDLK_RETURN)
                        {
                            const int direction = event.key.key == SDLK_LEFT ? -1 : 1;
                            if (row == 0 && event.key.key == SDLK_RETURN)
                                roomMenu->selectNext();
                            else if (row == 1)
                                newRoomMode = newRoomMode == nx3d::GameMode::deathmatch ?
                                        nx3d::GameMode::bomb :
                                              newRoomMode == nx3d::GameMode::bomb ?
                                        nx3d::GameMode::gungame : nx3d::GameMode::deathmatch;
                            else if (row == 2)
                                newRoomShipment = !newRoomShipment;
                            else if (row == 3)
                                newRoomMaxPlayers = std::clamp<int>(
                                        static_cast<int>(newRoomMaxPlayers) + direction, 2, 16);
                            else if (nx3d::supportsTeamDamageOption(newRoomMode) && row == 4)
                                newRoomTeamDamage = !newRoomTeamDamage;
                            else if (row == (nx3d::supportsTeamDamageOption(newRoomMode) ? 5 : 4) &&
                                     event.key.key == SDLK_RETURN)
                            {
                                if (newRoomName.find_first_not_of(" \t\r\n") == std::string::npos)
                                {
                                    ui->statusText.setString("Enter a room name");
                                    continue;
                                }
                                knownRoomIds.clear();
                                for (const auto& room : client_api.getActiveRooms())
                                    knownRoomIds.insert(room.getId());
                                const std::string name =
                                        std::string(newRoomShipment ? "Shipment " : "Dust2 ") +
                                        (newRoomMode == nx3d::GameMode::bomb ? "Bomb" :
                                         newRoomMode == nx3d::GameMode::gungame ? "GunGame" : "DM") +
                                        (nx3d::supportsTeamDamageOption(newRoomMode) &&
                                         newRoomTeamDamage ? " FF" : "") +
                                        " | " + newRoomName;
                                tcp_client.sendMessage(packet::Room::Management::create(
                                        client_api, name, nexilis::RoomData::Context::_3D,
                                        newRoomMaxPlayers));
                                creatingRoom = true;
                                creatingRoomTimeout = 5.0f;
                                SDL_StopTextInput(window.getSDLWindow());
                                currentState = State::Lobby;
                                showLobbyRooms();
                                ui->statusText.setString("Creating room...");
                            }
                            else if (row == (nx3d::supportsTeamDamageOption(newRoomMode) ? 6 : 5) &&
                                     event.key.key == SDLK_RETURN)
                            {
                                SDL_StopTextInput(window.getSDLWindow());
                                currentState = State::Lobby;
                                showLobbyRooms();
                            }
                            if (currentState == State::CreateRoom && row >= 1 && row <= 4)
                                showCreateRoom();
                        }
                    }
                    else if (currentState == State::Lobby && roomMenu && !joiningRoom && !creatingRoom)
                    {
                        if (event.key.key == SDLK_UP)
                            roomMenu->selectNext();
                        else if (event.key.key == SDLK_DOWN)
                            roomMenu->selectPrevious();
                        else if (event.key.key == SDLK_RETURN)
                        {
                            const int idx = roomMenu->getSelectedIndex();
                            if (idx == static_cast<int>(rooms.size()))
                            {
                                currentState = State::CreateRoom;
                                roomMenu->clearItems();
                                showCreateRoom();
                                SDL_StartTextInput(window.getSDLWindow());
                            }
                            else if (idx >= 0 && idx < static_cast<int>(rooms.size()))
                                joinRoom(rooms[idx].getId(), rooms[idx].getName());
                        }
                    }
                }
                if (event.type == SDL_EVENT_TEXT_INPUT && currentState == State::CreateRoom &&
                    roomMenu && roomMenu->getSelectedIndex() == 0)
                {
                    const std::string incoming = chat::sanitize(event.text.text);
                    if (incoming.find_first_of("\r\n|") == std::string::npos)
                    {
                        chat::appendWithinByteLimit(newRoomName, incoming, 32);
                        showCreateRoom();
                    }
                }
                if (event.type == SDL_EVENT_WINDOW_RESIZED)
                {
                    window.resize();
                    auto s = window.getSize();
                    renderer.setViewPort(s.x, s.y);
                }
                if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && currentState == State::TeamSelect)
                {
                    if (event.button.button == SDL_BUTTON_LEFT)
                    {
                        int live_w = 0, live_h = 0;
                        SDL_GetWindowSize(window.getSDLWindow(), &live_w, &live_h);
                        float mx = (static_cast<float>(event.button.x) / static_cast<float>(live_w ? live_w : 1)) * 2.0f - 1.0f;
                        float my = 1.0f - (static_cast<float>(event.button.y) / static_cast<float>(live_h ? live_h : 1)) * 2.0f;

                        if (mx >= -0.8f && mx <= -0.15f && my >= 0.0f && my <= 0.15f)
                        {
                            enterGame("Counter Terrorist");
                        }
                        else if (mx >= 0.15f && mx <= 0.8f && my >= 0.0f && my <= 0.15f)
                        {
                            enterGame("Terrorist");
                        }
                    }
                }
                if (event.type == SDL_EVENT_MOUSE_MOTION && currentState == State::Game)
                {
                    camera.rotate(event.motion.xrel, event.motion.yrel);
                }
            }
        }
        else if (currentState == State::Paused)
        {
            SDL_Event event;
            while (input.pollEvent(event))
            {
                if (event.type == SDL_EVENT_QUIT)
                {
                    cleanQuit();
                }
                if (event.type == SDL_EVENT_KEY_DOWN)
                {
                    if (event.key.key == SDLK_ESCAPE)
                    {
                        resumeGame();
                    }
                }
                if (event.type == SDL_EVENT_WINDOW_RESIZED)
                {
                    window.resize();
                    auto size = window.getSize();
                    renderer.setViewPort(size.x, size.y);
                }
                if (event.type == SDL_EVENT_MOUSE_MOTION)
                {
                    int live_w = 0, live_h = 0;
                    SDL_GetWindowSize(window.getSDLWindow(), &live_w, &live_h);
                    float mx = (static_cast<float>(event.motion.x) / static_cast<float>(live_w ? live_w : 1)) * 2.0f - 1.0f;
                    float my = 1.0f - (static_cast<float>(event.motion.y) / static_cast<float>(live_h ? live_h : 1)) * 2.0f;
                    quitHovered = (mx >= -0.42f && mx <= 0.42f && my >= -0.37f && my <= -0.25f);
                    settingsHovered = (mx >= -0.42f && mx <= 0.42f && my >= -0.17f && my <= -0.05f);
                    ctTeamHovered = selectedRoomGameMode != nx3d::GameMode::gungame &&
                                    (mx >= -0.44f && mx <= -0.02f && my >= 0.10f && my <= 0.23f);
                    tTeamHovered = selectedRoomGameMode != nx3d::GameMode::gungame &&
                                   (mx >= 0.02f && mx <= 0.44f && my >= 0.10f && my <= 0.23f);
                }
                if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT)
                {
                    int live_w = 0, live_h = 0;
                    SDL_GetWindowSize(window.getSDLWindow(), &live_w, &live_h);
                    float mx = (static_cast<float>(event.button.x) / static_cast<float>(live_w ? live_w : 1)) * 2.0f - 1.0f;
                    float my = 1.0f - (static_cast<float>(event.button.y) / static_cast<float>(live_h ? live_h : 1)) * 2.0f;
                    if (game_mode && selectedRoomGameMode != nx3d::GameMode::gungame &&
                        mx >= -0.44f && mx <= -0.02f && my >= 0.10f && my <= 0.23f)
                    {
                        game_mode->changeTeam(*this, "Counter Terrorist");
                        resumeGame();
                        break;
                    }
                    if (game_mode && selectedRoomGameMode != nx3d::GameMode::gungame &&
                        mx >= 0.02f && mx <= 0.44f && my >= 0.10f && my <= 0.23f)
                    {
                        game_mode->changeTeam(*this, "Terrorist");
                        resumeGame();
                        break;
                    }
                    if (mx >= -0.42f && mx <= 0.42f && my >= -0.17f && my <= -0.05f)
                    {
                        openSettings();
                        break;
                    }
                    else if (mx >= -0.42f && mx <= 0.42f && my >= -0.37f && my <= -0.25f)
                    {
                        cleanQuit();
                    }
                }
            }
        }
        else if (currentState == State::Settings)
        {
            SDL_Event event;
            while (input.pollEvent(event))
            {
                if (event.type == SDL_EVENT_QUIT)
                    cleanQuit();
                else if (event.type == SDL_EVENT_WINDOW_RESIZED)
                {
                    window.resize();
                    auto size = window.getSize();
                    renderer.setViewPort(size.x, size.y);
                }
                else if (event.type == SDL_EVENT_KEY_DOWN)
                {
                    if ((event.key.key == SDLK_ESCAPE || event.key.key == SDLK_BACKSPACE) && !event.key.repeat)
                    {
                        closeSettings();
                        break;
                    }
                    if (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_BACKSPACE) continue;
                    int& row = crosshairEditor ? crosshairRow : settingsRow;
                    const int count = crosshairEditor ? ui::Ui::kCrosshairRowCount : ui::Ui::kSettingsRowCount;
                    if (event.key.key == SDLK_UP) row = (row + count - 1) % count;
                    else if (event.key.key == SDLK_DOWN) row = (row + 1) % count;
                    else if (crosshairEditor && event.key.key == SDLK_SPACE)
                        crosshairPreviewSpread = 9.0f;
                    else if (event.key.key == SDLK_LEFT || event.key.key == SDLK_RIGHT ||
                             (event.key.key == SDLK_RETURN && !event.key.repeat))
                    {
                        const int direction = event.key.key == SDLK_LEFT ? -1 : 1;
                        if (crosshairEditor) changeCrosshairSetting(row, direction);
                        else if (!event.key.repeat) changeSetting(row, direction);
                    }
                    refreshSettings();
                }
                else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT)
                    crosshairDraggingRow = -1;
                else if (event.type == SDL_EVENT_MOUSE_MOTION ||
                         (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT))
                {
                    int width = 0, height = 0;
                    SDL_GetWindowSize(window.getSDLWindow(), &width, &height);
                    const bool click = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                    const float px = click ? event.button.x : event.motion.x;
                    const float py = click ? event.button.y : event.motion.y;
                    const float x = px / static_cast<float>(width ? width : 1) * 2.0f - 1.0f;
                    const float y = 1.0f - py / static_cast<float>(height ? height : 1) * 2.0f;
                    if (crosshairEditor && crosshairDraggingRow >= 0 && !click)
                    {
                        dragCrosshairSlider(crosshairDraggingRow, x);
                        continue;
                    }
                    const int row = ui->settingsRowAt(x, y);
                    if (row >= 0)
                    {
                        if (crosshairEditor)
                        {
                            crosshairRow = row;
                            if (click && ui->crosshairSliderAt(row, x, y))
                            {
                                crosshairDraggingRow = row;
                                dragCrosshairSlider(row, x);
                            }
                            else if (click) changeCrosshairSetting(row, ui->settingsDirectionAt(x));
                        }
                        else
                        {
                            settingsRow = row;
                            if (click) changeSetting(row, row == 9 ? 1 : ui->settingsDirectionAt(x));
                        }
                        refreshSettings();
                    }
                    const bool back = crosshairEditor
                        ? x >= -0.90f && x <= -0.30f && y >= -0.80f && y <= -0.72f
                        : x >= -0.30f && x <= 0.30f && y >= -0.64f && y <= -0.52f;
                    if (click && back)
                    {
                        closeSettings();
                        break;
                    }
                    if (click && crosshairEditor && x >= 0.26f && x <= 0.90f && y >= -0.68f && y <= 0.52f)
                        crosshairPreviewSpread = 9.0f;
                }
            }
        }
        else if (currentState == State::Buy)
        {
            SDL_Event event;
            while (input.pollEvent(event))
            {
                if (event.type == SDL_EVENT_QUIT)
                    cleanQuit();
                else if (event.type == SDL_EVENT_WINDOW_RESIZED)
                {
                    window.resize();
                    auto size = window.getSize();
                    renderer.setViewPort(size.x, size.y);
                }
                else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
                {
                    if (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_B)
                        closeBuyMenu();
                    else if (event.key.key == SDLK_TAB)
                    {
                        buyStyle = buyStyle == ui::Ui::BuyStyle::List ? ui::Ui::BuyStyle::Radial :
                                   buyStyle == ui::Ui::BuyStyle::Radial ? ui::Ui::BuyStyle::Cs2 :
                                                                           ui::Ui::BuyStyle::List;
                        ui->showBuyMenu(buyStyle, economyState,
                                        ui->teamDisplayText.getString(), buyNotice,
                                        selectedRoomGameMode == nx3d::GameMode::bomb);
                    }
                }
                else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
                         event.button.button == SDL_BUTTON_LEFT)
                {
                    int width = 0, height = 0;
                    SDL_GetWindowSize(window.getSDLWindow(), &width, &height);
                    const float x = static_cast<float>(event.button.x) / static_cast<float>(width ? width : 1) * 2.0f - 1.0f;
                    const float y = 1.0f - static_cast<float>(event.button.y) / static_cast<float>(height ? height : 1) * 2.0f;
                    const int index = ui->buyItemAt(x, y);
                    if (index >= 0 && ready && client_api.clientInRoom())
                    {
                        tcp_client.sendMessage(packet::Room::Player3D::matchAction(
                                client_api, nx3d::economy::kItems[static_cast<std::size_t>(index)].action));
                    }
                }
            }
        }
        else if (currentState == State::Game && chatActive)
        {
            // Chat typing takes over the keyboard: events are polled manually
            // (like the menu states) so they don't feed player movement,
            // weapon handling or the camera through `eventHandler`.
            SDL_Event event;
            while (input.pollEvent(event))
            {
                if (event.type == SDL_EVENT_QUIT)
                {
                    cleanQuit();
                }
                if (event.type == SDL_EVENT_KEY_DOWN)
                {
                    if (event.key.key == SDLK_ESCAPE)
                    {
                        closeChat(false);
                    }
                    else if (event.key.key == SDLK_RETURN)
                    {
                        closeChat(true);
                    }
                    else if (event.key.key == SDLK_BACKSPACE && !chatInput.empty())
                    {
                        chat::popBack(chatInput);
                    }
                }
                if (event.type == SDL_EVENT_TEXT_INPUT)
                {
                    chat::appendWithinLimit(chatInput, event.text.text);
                }
                if (event.type == SDL_EVENT_WINDOW_RESIZED)
                {
                    window.resize();
                    auto s = window.getSize();
                    renderer.setViewPort(s.x, s.y);
                }
            }
        }
        else
        {
            const bool canMove = currentState != State::Game || canMovePlayer();
            eventHandler.handleEvents(input, movement_controller, delta_time, canMove);
        }

        // Pausing stops player input, but an airborne player still needs
        // gravity and ground detection so they do not remain suspended until
        // the game is resumed.
        if ((currentState == State::Paused || currentState == State::Settings ||
             currentState == State::Buy) &&
            !movement_controller.isOnGround())
        {
            static const std::unordered_map<SDL_Keycode, bool> noMovementKeys = {
                    {SDLK_W, false}, {SDLK_S, false}, {SDLK_A, false},
                    {SDLK_D, false}, {SDLK_SPACE, false},
                    {SDLK_LSHIFT, false}, {SDLK_RSHIFT, false},
                    {SDLK_LCTRL, false}, {SDLK_RCTRL, false}};
            movement_controller.processInput(noMovementKeys, delta_time);
        }

        const auto size = window.getSize();
        if ((currentState == State::Game || currentState == State::Buy) && ui)
        {
            int pixelWidth = 0, pixelHeight = 0;
            SDL_GetWindowSizeInPixels(window.getSDLWindow(), &pixelWidth, &pixelHeight);
            if (currentState == State::Game)
                ui->prepareScopeOverlay(pixelWidth, pixelHeight);
            ui->killFeed().prepare(pixelWidth, pixelHeight);
        }
        if (size.x > 0 && size.y > 0)
            camera.setAspectRatio(static_cast<float>(size.x) / static_cast<float>(size.y));

        if (ready && client_api.clientInRoom() &&
            (currentState == State::Game || currentState == State::Buy ||
             currentState == State::Paused || currentState == State::Settings))
        {
            input_send_elapsed += delta_time;
            if (input_send_elapsed >= kMovementSendInterval)
            {
                glm::vec3 direction(0.0f);
                const glm::vec3 front = camera.getFront();
                const glm::vec3 forward = glm::normalize(glm::vec3(front.x, 0.0f, front.z));
                const glm::vec3 right = glm::normalize(glm::vec3(camera.getRight().x, 0.0f,
                                                                  camera.getRight().z));
                const bool canMove = currentState == State::Game && canMovePlayer();
                if (canMove)
                {
                    if (eventHandler.movementKeyDown(SDLK_W)) direction += forward;
                    if (eventHandler.movementKeyDown(SDLK_S)) direction -= forward;
                    if (eventHandler.movementKeyDown(SDLK_A)) direction -= right;
                    if (eventHandler.movementKeyDown(SDLK_D)) direction += right;
                    if (glm::length(direction) > 0.0f)
                        direction = glm::normalize(direction);
                }
                const float yaw = std::atan2(-front.x, -front.z);
                uint8_t flags = 0;
                if (canMove && eventHandler.movementKeyDown(SDLK_SPACE))
                    flags |= nx3d::kMoveJump;
                if (movement_controller.isCrouched())
                    flags |= nx3d::kMoveCrouch;
                if (canMove && (eventHandler.movementKeyDown(SDLK_LSHIFT) ||
                                eventHandler.movementKeyDown(SDLK_RSHIFT)))
                    flags |= nx3d::kMoveSilentWalk;
                tcp_client.sendMessage(packet::Room::Player3D::movement(
                        client_api,
                        nexilis::Vector3f({direction.x, static_cast<float>(flags), direction.z}),
                        0.0f, yaw));
                // Keep the remainder so a slow frame does not permanently
                // lower the send rate; cap the backlog so a long stall does
                // not emit a burst of stale input packets.
                input_send_elapsed = std::min(input_send_elapsed - kMovementSendInterval,
                                              kMovementSendInterval);
            }

            if (auto self = client_api.getClientFromRoom(client_api.getClientId()))
            {
                const auto serverPosition = self->getObject3D().getPosition();
                const glm::vec3 authoritative(serverPosition.x, serverPosition.y,
                                              serverPosition.z);
                if (pendingSpawnSync)
                {
                    const bool spawnArrived = spawnSyncBaseline
                        ? glm::distance(authoritative, *spawnSyncBaseline) > 0.01f
                        : glm::length(authoritative) > 0.01f;
                    if (spawnArrived)
                    {
                        movement_controller.resetVerticalMotion();
                        pendingSpawnSync = false;
                        camera.setPosition(authoritative);
                        lastLocalServerPosition = authoritative;
                    }
                }
                if (!pendingSpawnSync)
                {
                    const bool fresh = !lastLocalServerPosition ||
                            glm::distance(*lastLocalServerPosition, authoritative) > 0.001f;
                    const bool teleported = lastLocalServerPosition &&
                            glm::distance(*lastLocalServerPosition, authoritative) >= 120.0f;
                    const bool resting = isMatchStarting() || (game_mode && !game_mode->canMove()) ||
                            (!eventHandler.movementKeyDown(SDLK_W) &&
                             !eventHandler.movementKeyDown(SDLK_A) &&
                             !eventHandler.movementKeyDown(SDLK_S) &&
                             !eventHandler.movementKeyDown(SDLK_D) &&
                             !eventHandler.movementKeyDown(SDLK_SPACE) &&
                             !eventHandler.movementKeyDown(SDLK_LCTRL) &&
                             !eventHandler.movementKeyDown(SDLK_RCTRL) &&
                             movement_controller.isOnGround());
                    camera.setPosition(reconcileLocalPosition(
                            camera.getPosition(), authoritative,
                            std::clamp(delta_time, 0.0f, 0.05f),
                            fresh || resting, teleported));
                    lastLocalServerPosition = authoritative;
                }
            }
        }

        if (sunCube)
        {
            const glm::vec3 center(-320.0f, 100.0f, -1120.0f);
            const glm::vec3 position = center + renderer.getSunDirection() * 6000.0f;
            sunCube->setModel(glm::scale(glm::translate(glm::mat4(1.0f), position),
                                          glm::vec3(90.0f)));
        }
        if (scene_manager.getCurrentScene()->getId() == game_scene_id)
            renderer.setBackgroundColor(0.46f, 0.65f, 0.86f, 1.0f);
        else
            renderer.setBackgroundColor(0.1f, 0.1f, 0.2f, 1.0f);

        // --- Render ---
        updateMatchStartDisplay();
        renderer.render();

        // --- Physics ---
        shared_world->stepSimulation(1.0f / 60.f);

        // --- Game update + network sync ---
        if (currentState == State::Game || currentState == State::Buy)
        {
            camera.updateRecoil(delta_time);

            // Keep the 3D audio listener glued to the camera so positional
            // sounds (other players' shots and footsteps) pan and attenuate
            // relative to where the player is looking.
            audio_system.setListener(
                    camera.getPosition(), camera.getFront(), camera.getWorldUp());

            if (game_mode)
            {
                game_mode->update(*this, delta_time);
                if (buyErrorSeconds > 0.0f)
                {
                    buyErrorSeconds = std::max(0.0f, buyErrorSeconds - delta_time);
                    ui->matchStatusText.setString(buyError);
                }
                if (currentState == State::Buy)
                {
                    const auto pos = camera.getPosition();
                    if (!game_mode->canBuy() ||
                        !nx3d::economy::inBuyZone(ui->teamDisplayText.getString(),
                                                  pos.x, pos.y, pos.z,
                                                  nx3d::isShipmentMap(mapFilePath)))
                        closeBuyMenu();
                }
                const std::string deathText = game_mode->isEliminated() ? "WASTED" : "";
                if (ui->wastedText.getString() != deathText)
                    ui->wastedText.setString(deathText);
            }

            if (ready && client_api.clientInRoom())
            {
                syncRemotePlayerTransforms(delta_time);
                syncRemoteObjects();
                syncRemoteGameItems();
            }

            // Chat window refresh: blinking cursor on the input line while
            // typing, plus the visibility countdown and row re-sync.
            if (chatActive)
            {
                std::string chatDisplay =
                        chat::tail(chatInput, chat::kLineCharacters - 1) +
                        (((frameCount / 30) % 2 == 0) ? "|" : " ");
                if (chatDisplay != lastChatDisplay)
                {
                    lastChatDisplay = chatDisplay;
                    ui->setChatInput(chatDisplay);
                }
            }
            updateChatWindow(delta_time);
        }

        window.update();
        const int fpsCap = kFpsCaps[fpsCapIndex];
        if (fpsCap > 0)
        {
            const Uint64 elapsed = SDL_GetTicksNS() - frameStart;
            const Uint64 target = 1000000000ULL / static_cast<Uint64>(fpsCap);
            if (elapsed < target)
                SDL_DelayPrecise(target - elapsed);
        }
    }
}

void ClientApp::animatePlayerHit(uint64_t playerId)
{
    if (!remote_dead_players.contains(playerId))
        remote_player_animations[playerId].hitTime = 0.22f;
}

void ClientApp::retireRemotePlayerParts(RemotePlayerVisual& visual)
{
    if (visual.heldItem)
    {
        scene_manager.getCurrentScene()->removeObject(visual.heldItem->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.heldItem));
    }
    if (visual.magazine)
    {
        scene_manager.getCurrentScene()->removeObject(visual.magazine->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.magazine));
    }
    if (visual.bolt)
    {
        scene_manager.getCurrentScene()->removeObject(visual.bolt->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.bolt));
    }
    if (visual.weapon)
    {
        scene_manager.getCurrentScene()->removeObject(visual.weapon->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.weapon));
    }
    for (auto& part : visual.parts)
    {
        if (!part)
            continue;
        scene_manager.getCurrentScene()->removeObject(part->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(part));
    }
}

void ClientApp::setRemotePlayerWeapon(RemotePlayerVisual& visual,
                                       const std::string& weapon,
                                       const glm::vec3& position)
{
    const auto* object = nx3d::findNXObject(weapon);
    if (!object)
        return;
    if (object->kind != nx3d::NXObjectKind::firearm)
    {
        if (visual.heldItemType == weapon)
            return;
        if (visual.heldItem)
        {
            scene_manager.getCurrentScene()->removeObject(visual.heldItem->getId());
            pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.heldItem));
        }
        visual.heldItemType = weapon;
        visual.heldItem = std::make_shared<vk::OBJModel>(
                renderer.getDevice(), renderer.getPhysicalDevice(),
                renderer.getCommandPool(), renderer.getGraphicsQueue(),
                nx3d::projectAssetPath(std::string(object->visual.worldModel)),
                nx3d::projectAssetPath(std::string(object->visual.worldMaterial)),
                descriptorPool, descriptorSetLayout,
                blt::ObjectData({}, 0.0f, position, default_size));
        scene_manager.getCurrentScene()->addObject(visual.heldItem);
        return;
    }
    if (visual.heldItem)
    {
        scene_manager.getCurrentScene()->removeObject(visual.heldItem->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.heldItem));
        visual.heldItemType.clear();
    }
    if (visual.weaponType == weapon)
        return;
    if (visual.weapon)
    {
        scene_manager.getCurrentScene()->removeObject(visual.weapon->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.weapon));
    }
    if (visual.magazine)
    {
        scene_manager.getCurrentScene()->removeObject(visual.magazine->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.magazine));
    }
    if (visual.bolt)
    {
        scene_manager.getCurrentScene()->removeObject(visual.bolt->getId());
        pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.bolt));
    }
    visual.weaponType = weapon;
    const auto& profile = gamemode::getWeaponProfile(weapon);
    const std::string modelBase = nx3d::projectAssetPath("weapons/" + weapon);
    visual.weapon = std::make_shared<vk::OBJModel>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue(),
            modelBase + "_body.obj", profile.mtl_path, descriptorPool, descriptorSetLayout,
            blt::ObjectData({}, 0.0f, position, default_size));
    scene_manager.getCurrentScene()->addObject(visual.weapon);
    visual.magazine = std::make_shared<vk::OBJModel>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue(),
            modelBase + "_magazine.obj", profile.mtl_path,
            descriptorPool, descriptorSetLayout,
            blt::ObjectData({}, 0.0f, position, default_size));
    scene_manager.getCurrentScene()->addObject(visual.magazine);
    visual.bolt = std::make_shared<vk::OBJModel>(
            renderer.getDevice(), renderer.getPhysicalDevice(),
            renderer.getCommandPool(), renderer.getGraphicsQueue(),
            modelBase + "_bolt.obj", profile.mtl_path,
            descriptorPool, descriptorSetLayout,
            blt::ObjectData({}, 0.0f, position, default_size));
    scene_manager.getCurrentScene()->addObject(visual.bolt);
}

void ClientApp::animatePlayerDeath(uint64_t playerId)
{
    if (!remote_dead_players.insert(playerId).second)
        return;

    auto it = remote_players.find(playerId);
    if (it == remote_players.end())
        return;

    const auto& motion = remote_player_animations[playerId];
    auto& visual = it->second;
    retireRemotePlayerParts(visual);
    scene_manager.getCurrentScene()->addObject(visual.ragdoll);
    if (auto* body = visual.ragdoll->getRigidBody())
    {
        shared_world->removeRigidBody(body);
        visual.ragdoll->setCollisionSize(btVector3(18.0f, 38.0f, 14.0f));
        btVector3 inertia(0.0f, 0.0f, 0.0f);
        body->getCollisionShape()->calculateLocalInertia(65.0f, inertia);
        body->setMassProps(65.0f, inertia);
        body->updateInertiaTensor();
        body->setCollisionFlags(body->getCollisionFlags() & ~btCollisionObject::CF_STATIC_OBJECT);
        btTransform transform;
        transform.setIdentity();
        transform.setOrigin(btVector3(motion.position.x, motion.position.y - 26.0f,
                                      motion.position.z));
        transform.setRotation(btQuaternion(btVector3(0.0f, 1.0f, 0.0f), motion.facing));
        body->setWorldTransform(transform);
        body->getMotionState()->setWorldTransform(transform);
        body->setDamping(0.35f, 0.45f);
        body->setGravity(btVector3(0.0f, -450.0f, 0.0f));
        addCosmeticRigidBody(*shared_world, *body);
        body->setLinearVelocity(btVector3(-std::sin(motion.facing) * 105.0f, 55.0f,
                                          -std::cos(motion.facing) * 105.0f));
        body->setAngularVelocity(btVector3(3.2f, 0.8f, 1.0f));
        body->activate();
    }
    death_animations.push_back({std::move(visual.ragdoll), motion.position, motion.facing, 0.0f});
    remote_players.erase(it);
    remote_player_animations.erase(playerId);
}

void ClientApp::animatePlayerRespawn(uint64_t playerId)
{
    remote_dead_players.erase(playerId);
    remote_player_animations.erase(playerId);
}

void ClientApp::syncRemotePlayerTransforms(float deltaTime)
{
    const float dt = std::clamp(deltaTime, 0.0f, 0.05f);
    player_animation_clock += dt;

    for (const auto& event : client_api.consumeAnimationEvents())
    {
        if (event.room_id != client_api.clientRoomId())
            continue;
        if (event.client_id == client_api.getClientId())
        {
            if (game_mode)
                game_mode->onAuthoritativeAnimation(*this, event.state, event.weapon,
                                                    event.duration);
            continue;
        }
        auto& motion = remote_player_animations[event.client_id];
        if (!event.weapon.empty())
            motion.weapon = event.weapon;
        if (event.state == "shooting" || event.state == "reloading")
        {
            motion.action = event.state;
            motion.actionDuration = std::max(0.01f, event.duration);
            motion.actionRemaining = motion.actionDuration;
            if (event.state == "shooting")
                motion.shotElapsed = 0.0f;
        }
        else if (event.state == "equipped")
        {
            motion.action.clear();
            motion.actionRemaining = 0.0f;
        }
        else if (event.state == "idle" || event.state == "running" ||
                 event.state == "crouching" || event.state == "sneaking")
        {
            motion.locomotion = event.state;
            motion.authoritative = true;
        }
    }

    for (auto it = death_animations.begin(); it != death_animations.end();)
    {
        it->elapsed += dt;
        if (it->elapsed >= 2.5f)
        {
            scene_manager.getCurrentScene()->removeObject(it->model->getId());
            pendingDestroy[(frameCount - 1) % 3].push_back(std::move(it->model));
            it = death_animations.erase(it);
            continue;
        }

        if (auto* body = it->model->getRigidBody())
        {
            btTransform transform;
            body->getMotionState()->getWorldTransform(transform);
            const auto& origin = transform.getOrigin();
            const auto& rotation = transform.getRotation();
            glm::mat4 pose = glm::translate(glm::mat4(1.0f),
                                            glm::vec3(origin.x(), origin.y(), origin.z()));
            pose *= glm::mat4_cast(glm::quat(rotation.w(), rotation.x(), rotation.y(), rotation.z()));
            pose = glm::translate(pose, glm::vec3(0.0f, 26.0f, 0.0f));
            it->model->setModel(pose);
        }
        ++it;
    }

    auto room_id = client_api.clientRoomId();
    auto my_id = client_api.getClientId();
    auto players = client_api.getRemotePlayersSnapshot(room_id, my_id);
    const std::string ownTeam = ui->teamDisplayText.getString();
    std::unordered_map<uint64_t, std::string> playerNames;
    for (const auto& room : client_api.getActiveRooms())
    {
        if (room.getId() != room_id)
            continue;
        for (const auto& client : room.getClients())
            playerNames.emplace(client.getId(), client.getUsername());
        break;
    }

    for (auto& player : players)
    {
        const std::string team = game_mode ? game_mode->playerTeam(player.id) : std::string{};
        // A player still choosing a team is not yet in the game. Create the
        // figure once the server has announced its team, then replace it if
        // the server swaps sides at halftime.
        if (team.empty())
            continue;
        if (remote_dead_players.contains(player.id))
            continue;
        auto existing = remote_players.find(player.id);
        if (existing != remote_players.end() && remote_player_teams[player.id] != team)
        {
            retireRemotePlayerParts(existing->second);
            pendingDestroy[(frameCount - 1) % 3].push_back(std::move(existing->second.ragdoll));
            remote_players.erase(existing);
            remote_player_animations.erase(player.id);
        }
        if (remote_players.find(player.id) == remote_players.end())
        {
            auto& motion = remote_player_animations[player.id];
            if (motion.weapon.empty())
                motion.weapon = nx3d::economy::defaultWeapon(team);
            const char* model = team == "Terrorist" ? "terrorist" : "counter_terrorist";
            const std::string asset = std::string("players/") + model;
            RemotePlayerVisual visual;
            visual.ragdoll = std::make_shared<vk::OBJModel>(
                    renderer.getDevice(), renderer.getPhysicalDevice(),
                    renderer.getCommandPool(), renderer.getGraphicsQueue(),
                    nx3d::projectAssetPath(asset + ".obj"),
                    nx3d::projectAssetPath(asset + ".mtl"),
                    descriptorPool, descriptorSetLayout,
                    blt::ObjectData(shared_world, 0.0f,
                                    glm::vec3(player.x, player.y, player.z),
                                    default_size));
            if (auto* body = visual.ragdoll->getRigidBody())
                addCosmeticRigidBody(*shared_world, *body);
            for (std::size_t i = 0; i < visual.parts.size(); ++i)
            {
                visual.parts[i] = std::make_shared<vk::OBJModel>(
                        renderer.getDevice(), renderer.getPhysicalDevice(),
                        renderer.getCommandPool(), renderer.getGraphicsQueue(),
                        nx3d::projectAssetPath(asset + "_" + kPlayerParts[i] + ".obj"),
                        nx3d::projectAssetPath(asset + ".mtl"),
                        descriptorPool, descriptorSetLayout,
                        blt::ObjectData({}, 0.0f,
                                        glm::vec3(player.x, player.y, player.z),
                                        default_size));
            }
            for (const auto& part : visual.parts)
                scene_manager.getCurrentScene()->addObject(part);
            setRemotePlayerWeapon(visual, motion.weapon,
                                  glm::vec3(player.x, player.y, player.z));
            remote_players[player.id] = std::move(visual);
            remote_player_teams[player.id] = team;
        }
    }

    std::vector<uint64_t> to_remove;
    for (auto& [id, visual] : remote_players)
    {
        auto it = std::find_if(players.begin(), players.end(),
                               [id](const auto& p)
                               { return p.id == id; });
        if (it == players.end())
        {
            retireRemotePlayerParts(visual);
            pendingDestroy[(frameCount - 1) % 3].push_back(std::move(visual.ragdoll));
            to_remove.push_back(id);
        }
    }
    for (auto id : to_remove)
    {
        remote_players.erase(id);
        remote_player_teams.erase(id);
        remote_player_animations.erase(id);
    }

    std::vector<ui::PlayerNameplate> nameplates;
    nameplates.reserve(players.size());
    const glm::mat4 viewProjection = camera.getProjectionMatrix() * camera.getViewMatrix();
    const glm::vec3 cameraPosition = camera.getPosition();
    for (auto& player : players)
    {
        auto it = remote_players.find(player.id);
        if (it != remote_players.end())
        {
            const glm::vec3 authoritative(player.x, player.y, player.z);
            auto& motion = remote_player_animations[player.id];
            if (!motion.initialized)
            {
                motion.position = authoritative;
                motion.facing = player.yaw;
                motion.initialized = true;
            }
            const glm::vec3 previous = motion.position;
            motion.position = smoothRemotePosition(motion.position, authoritative, dt);
            motion.facing = smoothRemoteFacing(motion.facing, player.yaw, dt);
            const glm::vec3 position = motion.position;
            setRemotePlayerWeapon(it->second, motion.weapon, position);

            const glm::vec2 movement(position.x - previous.x,
                                     position.z - previous.z);
            const float distance = glm::length(movement);
            const float speed = dt > 0.0f && distance < 40.0f ? distance / dt : 0.0f;
            const float measuredSpeed = std::clamp(speed / nx3d::kWalkSpeed, 0.0f, 1.0f);
            const float pace = !motion.authoritative ? measuredSpeed
                               : motion.locomotion == "running" ? 1.0f
                               : motion.locomotion == "sneaking"
                                       ? nx3d::kSilentWalkSpeed / nx3d::kWalkSpeed
                               : motion.locomotion == "crouching" ? measuredSpeed * 0.35f
                               : 0.0f;
            motion.speed += (pace - motion.speed) * std::min(1.0f, dt * 10.0f);
            motion.stride += motion.speed * dt * 7.0f;
            motion.hitTime = std::max(0.0f, motion.hitTime - dt);
            motion.actionRemaining = std::max(0.0f, motion.actionRemaining - dt);
            motion.shotElapsed += dt;
            const float bobScale = motion.locomotion == "running" ||
                                           motion.locomotion == "sneaking" ? 1.5f : 0.9f;
            const float bob = std::sin(motion.stride * 2.0f) * bobScale * motion.speed +
                              std::sin(player_animation_clock * 2.5f) * 0.22f * (1.0f - motion.speed);
            glm::mat4 pose = glm::translate(glm::mat4(1.0f), position + glm::vec3(0.0f, bob, 0.0f));
            pose = glm::rotate(pose, motion.facing, glm::vec3(0.0f, 1.0f, 0.0f));
            const float actionProgress = motion.actionDuration > 0.0f
                    ? 1.0f - motion.actionRemaining / motion.actionDuration : 1.0f;
            const float actionPose = motion.actionRemaining <= 0.0f ? 0.0f
                    : motion.action == "reloading" ? gun::reloadPose(actionProgress)
                                                   : std::sin(actionProgress * 3.14159265f);
            if (motion.action == "reloading")
                pose = glm::translate(pose, glm::vec3(0.0f, -2.0f * actionPose, 0.0f));
            else if (motion.action == "shooting")
                pose = glm::translate(pose, glm::vec3(0.0f, 0.0f, 1.2f * actionPose));
            pose = glm::rotate(pose, std::sin(motion.stride) * 0.045f * motion.speed +
                               (motion.action == "shooting" ? -0.08f * actionPose : 0.0f),
                               glm::vec3(1.0f, 0.0f, 0.0f));
            pose = glm::rotate(pose, std::sin(motion.stride) * 0.035f * motion.speed +
                               std::sin(motion.hitTime / 0.22f * 3.14159f) * 0.14f +
                               (motion.action == "reloading" ? 0.1f * actionPose : 0.0f),
                               glm::vec3(0.0f, 0.0f, 1.0f));
            if (std::abs(player.h - nx3d::kCrouchingEyeHeight) < 1.0f)
                pose = glm::scale(pose, glm::vec3(1.0f, nx3d::kCrouchingEyeHeight /
                                                        nx3d::kStandingEyeHeight, 1.0f));

            const float gait = std::sin(motion.stride) * motion.speed;
            const float legAmplitude = motion.locomotion == "running" ||
                                               motion.locomotion == "sneaking" ? 0.62f : 0.20f;
            const float armAmplitude = motion.locomotion == "running" ||
                                               motion.locomotion == "sneaking" ? 0.42f : 0.16f;
            const bool holdingGun = it->second.weapon != nullptr &&
                                    gamemode::hasWeaponProfile(motion.weapon);
            const bool holdingItem = it->second.heldItem != nullptr;
            const float readyPose = (holdingGun || holdingItem) ? (motion.locomotion == "running" ||
                                                   motion.locomotion == "sneaking" ? 0.48f : 0.78f)
                                               : 0.0f;
            float leftArm = readyPose - gait * armAmplitude;
            float rightArm = readyPose + gait * armAmplitude;
            if (motion.action == "shooting")
            {
                leftArm += (holdingGun ? 0.16f : 0.9f) * actionPose;
                rightArm += (holdingGun ? 0.27f : 1.2f) * actionPose;
            }
            else if (motion.action == "reloading")
            {
                leftArm += 0.55f * actionPose;
                rightArm -= 0.28f * actionPose;
            }
            auto& parts = it->second.parts;
            parts[0]->setModel(pose);
            parts[1]->setModel(rotateLimb(pose, {-11.4f, -12.4f, 0.0f}, leftArm));
            parts[2]->setModel(rotateLimb(pose, {11.4f, -12.4f, 0.0f}, rightArm));
            parts[3]->setModel(rotateLimb(pose, {-4.9f, -33.0f, 0.0f}, gait * legAmplitude));
            parts[4]->setModel(rotateLimb(pose, {4.9f, -33.0f, 0.0f}, -gait * legAmplitude));
            if (it->second.weapon)
            {
                const bool reloading = holdingGun && motion.action == "reloading";
                glm::mat4 gunPose;
                if (holdingGun)
                {
                    gunPose = glm::translate(
                            pose, glm::vec3(5.0f + (reloading ? 3.5f * actionPose : 0.0f),
                                            -22.0f - (reloading ? 8.0f * actionPose : 0.0f),
                                            -11.0f + (reloading ? 3.0f * actionPose : 0.0f)));
                    gunPose = glm::rotate(gunPose, reloading ? 0.65f * actionPose : 0.0f,
                                          glm::vec3(0.0f, 0.0f, 1.0f));
                    gunPose = glm::rotate(gunPose, 3.14159265f,
                                          glm::vec3(0.0f, 1.0f, 0.0f));
                    // The gun now points along +Z: push it back and lift the
                    // muzzle as each shot kicks.
                    const float kick = gun::shotKick(motion.shotElapsed);
                    gunPose = glm::translate(gunPose, glm::vec3(0.0f, 0.0f, -1.5f * kick));
                    gunPose = glm::rotate(gunPose, -0.15f * kick, glm::vec3(1.0f, 0.0f, 0.0f));
                }
                else
                {
                    gunPose = glm::translate(pose, glm::vec3(0.0f, -20.0f, 9.0f));
                    gunPose = glm::rotate(gunPose, 1.57079633f,
                                          glm::vec3(1.0f, 0.0f, 0.0f));
                }
                gunPose = glm::scale(gunPose, glm::vec3(
                        gamemode::getWeaponProfile(it->second.weaponType).ground_scale));
                gunPose = glm::translate(gunPose, glm::vec3(0.0f, 0.3f, -0.3f));
                it->second.weapon->setModel(gunPose);
                if (it->second.magazine)
                {
                    glm::mat4 magazinePose = glm::translate(
                            gunPose, glm::vec3(0.0f,
                                    -0.75f * (reloading
                                            ? gun::magazineTravel(actionProgress) : 0.0f),
                                    0.0f));
                    it->second.magazine->setModel(magazinePose);
                }
                if (it->second.bolt)
                {
                    const auto action = gun::weaponAction(it->second.weaponType);
                    const float travel = std::max(
                            gun::shotBoltTravel(action, motion.shotElapsed),
                            reloading ? gun::reloadBoltTravel(actionProgress) : 0.0f);
                    it->second.bolt->setModel(glm::translate(
                            gunPose, glm::vec3(0.0f, 0.0f, -action.boltTravel * travel)));
                }
            }
            if (it->second.heldItem)
            {
                const auto* held = nx3d::findNXObject(it->second.heldItemType);
                glm::mat4 itemPose = glm::translate(pose, glm::vec3(7.0f, -21.0f, -12.0f));
                itemPose = glm::rotate(itemPose, 3.14159265f,
                                       glm::vec3(0.0f, 1.0f, 0.0f));
                const float scale = held->kind == nx3d::NXObjectKind::bomb ? .35f :
                                    held->visual.worldScale;
                itemPose = glm::scale(itemPose, glm::vec3(scale));
                it->second.heldItem->setModel(itemPose);
            }

            auto name = playerNames.find(player.id);
            if (name != playerNames.end() && !name->second.empty())
            {
                ui::PlayerNameplate plate{player.id, chat::truncate(name->second, 24)};
                plate.enemy = !ownTeam.empty() && remote_player_teams.at(player.id) != ownTeam;
                const glm::vec3 head = glm::vec3(pose * glm::vec4(0.0f, 20.0f, 0.0f, 1.0f));
                const glm::vec4 clip = viewProjection * glm::vec4(head, 1.0f);
                if (clip.w > 0.0f && clip.z >= -clip.w && clip.z <= clip.w &&
                    glm::distance(cameraPosition, head) < 2000.0f)
                {
                    plate.anchor = glm::vec2(clip) / clip.w;
                    plate.visible = std::abs(plate.anchor.x) < 0.95f &&
                                    std::abs(plate.anchor.y) < 0.95f;
                    if (plate.visible && mapCollisionBody)
                    {
                        const btVector3 from(cameraPosition.x, cameraPosition.y, cameraPosition.z);
                        const btVector3 to(head.x, head.y, head.z);
                        btCollisionWorld::AllHitsRayResultCallback ray(from, to);
                        shared_world->rayTest(from, to, ray);
                        for (int i = 0; i < ray.m_collisionObjects.size(); ++i)
                            if (ray.m_collisionObjects[i] == mapCollisionBody)
                            {
                                plate.visible = false;
                                break;
                            }
                    }
                    if (plate.visible)
                    {
                        for (const auto& [id, smoke] : renderer.getSmoke().getEmitters())
                        {
                            if (smokeBlocksNameplate(smoke, cameraPosition, head))
                            {
                                plate.visible = false;
                                break;
                            }
                        }
                    }
                }
                nameplates.push_back(std::move(plate));
            }
        }
    }
    ui->updatePlayerNameplates(nameplates);

    for (auto it = remote_dead_players.begin(); it != remote_dead_players.end();)
    {
        if (std::none_of(players.begin(), players.end(),
                         [id = *it](const auto& player)
                         { return player.id == id; }))
            it = remote_dead_players.erase(it);
        else
            ++it;
    }
}

void ClientApp::syncRemoteObjects()
{
    auto room_id = client_api.clientRoomId();
    auto objects = client_api.getRemoteObjects3DSnapshot(room_id);

    for (auto& obj : objects)
    {
        if (remote_objects.find(obj.id) == remote_objects.end())
        {
            auto cube = std::make_shared<vk::TexturedCube>(
                    renderer.getDevice(), renderer.getPhysicalDevice(),
                    niilo_texture, descriptorPool, descriptorSetLayout,
                    blt::ObjectData(shared_world, 0.0f,
                                    glm::vec3(0.f, 0.f, 0.f), default_size));
            remote_objects[obj.id] = cube;
            scene_manager.getCurrentScene()->addObject(cube);
        }
    }

    std::vector<uint64_t> objects_to_remove;
    for (auto& [id, cube] : remote_objects)
    {
        auto it = std::find_if(objects.begin(), objects.end(),
                               [id](const auto& o)
                               { return o.id == id; });
        if (it == objects.end())
        {
            scene_manager.getCurrentScene()->removeObject(cube->getId());
            pendingDestroy[(frameCount - 1) % 3].push_back(std::move(cube));
            objects_to_remove.push_back(id);
        }
    }
    for (auto id : objects_to_remove)
        remote_objects.erase(id);

    for (auto& obj : objects)
    {
        auto it = remote_objects.find(obj.id);
        if (it != remote_objects.end())
        {
            it->second->setPosition({obj.x, obj.y, obj.z});
        }
    }
}

void ClientApp::syncRemoteGameItems()
{
    auto room_id = client_api.clientRoomId();
    auto game_items = client_api.getRemoteGameItemsSnapshot(room_id);

    for (auto& item : game_items)
    {
        const std::string weaponType(nx3d::ammunition::pickupWeaponType(item.item_type));
        const auto* groundObject = nx3d::findNXObject(weaponType);
        if (item.status == "on_ground" && groundObject &&
            (groundObject->kind == nx3d::NXObjectKind::firearm ||
             groundObject->kind == nx3d::NXObjectKind::bomb))
        {
            if (remote_game_items.find(item.id) == remote_game_items.end())
            {
                const auto& profile = gamemode::getWeaponProfile(weaponType);
                auto obj = std::make_shared<vk::OBJModel>(
                        renderer.getDevice(), renderer.getPhysicalDevice(),
                        renderer.getCommandPool(), renderer.getGraphicsQueue(),
                        profile.obj_path, profile.mtl_path,
                        descriptorPool, descriptorSetLayout,
                        blt::ObjectData(shared_world, 5.0f,
                                        glm::vec3(item.x, item.y, item.z),
                                        default_size),
                        false);
                obj->setCollisionSize(profile.half_extents);
                if (btRigidBody* body = obj->getRigidBody())
                {
                    addCosmeticRigidBody(*shared_world, *body);
                    body->setDamping(0.35f, 0.8f);
                    body->setSleepingThresholds(0.1f, 0.1f);
                }
                obj->rotate(glm::radians(90.0f), glm::vec3(0.0f, 0.0f, 1.0f));
                obj->scale(glm::vec3(profile.ground_scale));
                remote_game_items[item.id] = obj;
                scene_manager.getCurrentScene()->addObject(obj);
            }
        }
        else
        {
            if (remote_game_items.find(item.id) != remote_game_items.end())
            {
                scene_manager.getCurrentScene()->removeObject(remote_game_items[item.id]->getId());
                pendingDestroy[(frameCount - 1) % 3].push_back(std::move(remote_game_items[item.id]));
                remote_game_items.erase(item.id);
            }
        }
    }

    std::vector<uint64_t> game_items_to_remove;
    for (auto& [id, cube] : remote_game_items)
    {
        auto it = std::find_if(game_items.begin(), game_items.end(),
                               [id](const auto& i)
                               { return i.id == id; });
        if (it == game_items.end())
        {
            scene_manager.getCurrentScene()->removeObject(cube->getId());
            pendingDestroy[(frameCount - 1) % 3].push_back(std::move(cube));
            game_items_to_remove.push_back(id);
        }
    }
    for (auto id : game_items_to_remove)
        remote_game_items.erase(id);

    // Sync the physics-driven position of each on-ground item back to
    // its visual transform (guns fall under gravity and settle).
    for (auto& item : game_items)
    {
        auto it = remote_game_items.find(item.id);
        if (it != remote_game_items.end())
        {
            btVector3 p = it->second->getPosition();
            it->second->setPosition(glm::vec3(p.x(), p.y(), p.z()));
        }
    }
}

} // namespace nx3d::client
