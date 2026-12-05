#ifndef NX3D_CLIENT_APP_CLIENT_APP_HH
#define NX3D_CLIENT_APP_CLIENT_APP_HH

#include <client/gamemode/game_mode.hh>
#include <nexilis/server/authentication_mode.hh>
#include <client/audio/voice_pack.hh>
#include <client/crosshair/crosshair.hh>
#include <client/ui/ui.hh>
#include <shared/map_document.hh>
#include <shared/bullet_hole.hh>

#include <nexilis/client/client_api.hh>
#include <nexilis/protocol_manager.hh>
#include <nexilis/room_info.hh>
#include <nexilis/tcp_client.hh>
#include <nexilis/udp_client.hh>

#include <spear/spear_vulkan.hh>

#include <btBulletDynamicsCommon.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <array>
#include <chrono>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nx3d::server { class Host; }

namespace nx3d::client
{
class BrushModel;
class BulletHoleModel;
namespace editor { class MapEditor; }

namespace audio
{
/// Sound identifiers used by positional audio events sent to / received from
/// the server. Kept as raw bytes on the wire; matched against these constants.
inline constexpr uint8_t kSoundFootstep = 0;
inline constexpr uint8_t kSoundShoot = 1;
inline constexpr uint8_t kSoundReload = 2;
inline constexpr uint8_t kSoundPlanting = 3;
inline constexpr uint8_t kSoundAk47 = 4;
inline constexpr uint8_t kSoundM16 = 5;
inline constexpr uint8_t kSoundGlock = 6;
inline constexpr uint8_t kSoundUsp = 7;
inline constexpr uint8_t kSoundDeagle = 8;
inline constexpr uint8_t kSoundMp5 = 9;
inline constexpr uint8_t kSoundDefusing = 10;
inline constexpr uint8_t kSoundLauncher = 11;
inline constexpr uint8_t kSoundAwp = 12;
inline constexpr uint8_t kSoundShotgun = 13;
inline constexpr uint8_t shotSoundForWeapon(const std::string_view type)
{
    if (type == "m16") return kSoundM16;
    if (type == "m60") return kSoundM16;
    if (type == "glock") return kSoundGlock;
    if (type == "usp") return kSoundUsp;
    if (type == "deagle") return kSoundDeagle;
    if (type == "mp5") return kSoundMp5;
    if (type == "launcher") return kSoundLauncher;
    if (type == "awp") return kSoundAwp;
    if (type == "shotgun") return kSoundShotgun;
    return kSoundAk47;
}
} // namespace audio

/// Owns the entire client application: windowing, rendering, UI, networking and
/// the main game loop. Everything that is specific to how a room plays is
/// delegated to a gamemode that is chosen from the room the player joined.
class ClientApp
{
public:
    enum class State
    {
        ServerInput,
        Connecting,
        Lobby,
        CreateRoom,
        Joining,
        TeamSelect,
        Game,
        Buy,
        Paused,
        Settings,
        MapPreview
    };

    ClientApp(const std::string& initialServerAddress, const std::string& initialUsername,
              bool connectOnStart, bool previewMap = false,
              bool editMap = false, const std::string& mapPath = "",
              nexilis::server::AuthenticationMode authenticationMode = nexilis::server::AuthenticationMode::password_protected,
              const std::string& serverPublicKeyPin = "", bool singlePlayer = false,
              std::size_t singlePlayerBots = 5);
    ~ClientApp();

    ClientApp(const ClientApp&) = delete;
    ClientApp& operator=(const ClientApp&) = delete;

    /// Run the main loop until the user quits.
    void run();

    // --- General rendering / scene infrastructure ---------------------------
    spear::VulkanWindow window;
    spear::Camera camera;
    spear::SceneManager scene_manager;
    spear::physics::bullet::World bullet_world;
    std::shared_ptr<btDiscreteDynamicsWorld> shared_world;
    /// Static triangle-mesh body used to test whether map geometry blocks a shot.
    btRigidBody* mapCollisionBody = nullptr;
    std::string mapFilePath;
    bool editingMap = false;
    MapDocument mapDocument;
    std::shared_ptr<BrushModel> mapModel;
    std::vector<std::shared_ptr<spear::rendering::vulkan::OBJModel>> mapProps;
    std::deque<std::pair<uint64_t, std::shared_ptr<BulletHoleModel>>> bulletHoles;
    std::unordered_set<uint64_t> bulletHoleIds;
    uint64_t expiredBulletHoleId = 0;
    void addBulletHole(const nx3d::BulletHole& hole);
    void clearBulletHoles();
    void clearBulletHolesBefore(uint64_t firstValidId);
    std::unique_ptr<editor::MapEditor> mapEditor;
    void loadRoomMap(const std::string& roomName);
    void rebuildMapVisuals();
    void rebuildMapCollision();
    std::unique_ptr<btTriangleMesh> mapTriangles;
    std::unique_ptr<btBvhTriangleMeshShape> mapShape;
    std::unique_ptr<btDefaultMotionState> mapMotion;
    std::unique_ptr<btRigidBody> mapBody;
    spear::MovementController movement_controller;
    spear::rendering::vulkan::Renderer renderer;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
    spear::audio::AudioSystem audio_system;
    std::array<std::unique_ptr<spear::audio::Sound>, 9> gunshot_audio;
    spear::audio::Sound* gunshotSound(uint8_t sound);
    std::unique_ptr<spear::audio::Sound> awp_bolt_audio;
    std::unique_ptr<spear::audio::Sound> hitmarker_audio;
    std::unique_ptr<spear::audio::Sound> reload_audio;
    std::unique_ptr<spear::audio::Sound> empty_trigger_audio;
    std::unique_ptr<spear::audio::Sound> planting_audio;
    std::unique_ptr<spear::audio::Sound> defusing_audio;
    std::unique_ptr<spear::audio::Sound> bomb_beep_audio;
    std::unique_ptr<spear::audio::Sound> explosion_audio;
    std::array<std::array<std::unique_ptr<spear::audio::Sound>,
                          static_cast<std::size_t>(audio::VoiceCue::count)>,
               audio::kVoicePacks.size()> voicePackSounds;
    void playVoiceCue(audio::VoiceCue cue);
    std::unique_ptr<spear::audio::Sound> smoke_audio;
    std::unique_ptr<spear::audio::Sound> walk_audio;
    /// Short positional "step" clip for sounds other players make when
    /// walking. A single footfall cut from walk.mp3, played at world
    /// positions, so remote steps are spatialized and never collide with the
    /// local walk loop.
    std::unique_ptr<spear::audio::Sound> step_audio;
    spear::Time time_interface;
    spear::SDLInput input;
    spear::EventHandler eventHandler;
    std::unique_ptr<ui::Ui> ui;

    // --- Scenes -------------------------------------------------------------
    uint64_t lobby_scene_id = 0;
    uint64_t game_scene_id = 0;
    std::shared_ptr<spear::rendering::vulkan::Cube> sunCube;

    // --- Networking ---------------------------------------------------------
    std::string serverAddress;
    nexilis::server::AuthenticationMode authenticationMode;
    std::string serverPublicKeyPin;
    /// Shared join credential for password-protected servers.
    std::string joinPassword = "password";
    /// In-process game server while playing single player.
    std::unique_ptr<nx3d::server::Host> localServer;
    /// Bots that join each room of the single player server.
    std::size_t singlePlayerBots;
    /// Seconds left to retry connecting while the local server starts listening.
    float localServerConnectRetry = 0.0f;
    nexilis::ProtocolManager protocol_manager;
    nexilis::client::ClientAPI client_api;
    nexilis::TCPClient tcp_client;
    nexilis::UDPClient udp_client;
    std::atomic<bool> ready{false};
    float input_send_elapsed = 1.0f;
    std::optional<glm::vec3> lastLocalServerPosition;
    std::optional<glm::vec3> spawnSyncBaseline;
    bool pendingSpawnSync = false;
    std::optional<std::chrono::steady_clock::time_point> matchStartDeadline;
    bool isMatchStarting() const { return matchStartDeadline.has_value(); }
    std::mutex mtx;
    std::vector<nexilis::RoomInfo> rooms;
    std::vector<std::pair<std::size_t, std::size_t>> roomPlayerCounts;
    std::atomic<bool> joiningRoom{false};
    float joiningRoomTimeout = 0.0f;
    uint64_t selectedRoomId = 0;
    nx3d::GameMode selectedRoomGameMode = nx3d::GameMode::deathmatch;
    float serverPlayerCountRefresh = 0.0f;
    float roomRefresh = 0.0f;
    bool creatingRoom = false;
    float creatingRoomTimeout = 0.0f;
    std::unordered_set<uint64_t> knownRoomIds;
    std::unordered_map<uint64_t, ui::LeaderboardEntry> teamSelectPlayers;

    // --- Server address input ------------------------------------------------
    std::string serverAddressInput = "127.0.0.1";
    bool serverInputCleared = false;
    std::string lastServerDisplay;

    // --- Username input -------------------------------------------------------
    std::string username;
    std::string usernameInput;
    bool usernameInputCleared = false;
    std::string lastUsernameDisplay;
    /// 0 = server address field, 1 = username field.
    int activeTextInputField = 0;

    // --- Lobby room menu -----------------------------------------------------
    spear::ui::BaseMenuList* roomMenu = nullptr;
    bool menuPopulated = false;
    nx3d::GameMode newRoomMode = nx3d::GameMode::deathmatch;
    bool newRoomShipment = true;
    bool newRoomTeamDamage = false;
    uint32_t newRoomMaxPlayers = 8;
    std::string newRoomName;
    void showLobbyRooms(int selectedIndex = 0);
    void showCreateRoom();
    void joinRoom(uint64_t id, const std::string& name);

    // --- Pause / audio -------------------------------------------------------
    float audioVolume = 0.1f;
    std::size_t voicePackIndex = 0;
    bool quitHovered = false;
    bool ctTeamHovered = false;
    bool tTeamHovered = false;
    bool settingsHovered = false;
    int settingsRow = 0;
    bool crosshairEditor = false;
    int crosshairRow = 0;
    int crosshairPresetIndex = 0;
    int crosshairBackground = 0;
    int crosshairDraggingRow = -1;
    float crosshairPreviewSpread = 0.0f;
    CrosshairSettings crosshairSettings;
    std::unique_ptr<Crosshair> crosshair;
    int resolutionIndex = 0;
    bool fullscreen = false;
    int fpsCapIndex = 2;
    int graphicsDetail = 2;
    bool showFps = false;
    float fpsDisplayTimer = 0.0f;
    int fpsDisplayFrames = 0;
    nx3d::economy::Snapshot economyState;
    ui::Ui::BuyStyle buyStyle = ui::Ui::BuyStyle::List;
    std::string buyNotice;
    std::string buyError;
    float buyErrorSeconds = 0.0f;

    // --- Textures -------------------------------------------------------------
    std::shared_ptr<spear::rendering::vulkan::STBTexture> wallnut_texture;
    std::shared_ptr<spear::rendering::vulkan::STBTexture> niilo_texture;
    glm::vec3 default_size{1.0f};

    // --- Remote entities (network sync) --------------------------------------
    struct RemotePlayerVisual
    {
        // The complete model becomes the physics ragdoll on death. Living
        // players render separate parts so their arms and legs can move.
        std::shared_ptr<spear::rendering::vulkan::OBJModel> ragdoll;
        std::array<std::shared_ptr<spear::rendering::vulkan::OBJModel>, 5> parts;
        std::shared_ptr<spear::rendering::vulkan::OBJModel> weapon;
        std::shared_ptr<spear::rendering::vulkan::OBJModel> magazine;
        std::shared_ptr<spear::rendering::vulkan::OBJModel> bolt;
        std::string weaponType;
        std::shared_ptr<spear::rendering::vulkan::OBJModel> heldItem;
        std::string heldItemType;
    };
    std::unordered_map<uint64_t, RemotePlayerVisual> remote_players;
    std::unordered_map<uint64_t, std::string> remote_player_teams;
    struct RemotePlayerAnimation
    {
        glm::vec3 position{0.0f};
        float facing = 0.0f;
        float stride = 0.0f;
        float speed = 0.0f;
        float hitTime = 0.0f;
        std::string locomotion = "idle";
        std::string weapon;
        std::string action;
        float actionRemaining = 0.0f;
        float actionDuration = 0.0f;
        /// Seconds since the last shot; drives the gun's kick and bolt cycle.
        float shotElapsed = 10.0f;
        bool authoritative = false;
        bool initialized = false;
    };
    struct DeathAnimation
    {
        std::shared_ptr<spear::rendering::vulkan::OBJModel> model;
        glm::vec3 position{0.0f};
        float facing = 0.0f;
        float elapsed = 0.0f;
    };
    std::unordered_map<uint64_t, RemotePlayerAnimation> remote_player_animations;
    std::unordered_set<uint64_t> remote_dead_players;
    std::vector<DeathAnimation> death_animations;
    float player_animation_clock = 0.0f;
    std::unordered_map<uint64_t, std::shared_ptr<spear::rendering::vulkan::TexturedCube>> remote_objects;
    std::unordered_map<uint64_t, std::shared_ptr<spear::rendering::vulkan::OBJModel>> remote_game_items;
    std::vector<std::shared_ptr<spear::GameObject>> pendingDestroy[3];
    int frameCount = 0;

    // --- Active gamemode --------------------------------------------------------
    State currentState = State::ServerInput;
    std::unique_ptr<gamemode::GameMode> game_mode;

    // --- Chat ---------------------------------------------------------------------
    /// Whether the chat input line is open (typing "y" toggles it).
    bool chatActive = false;
    /// The text currently being typed (limited to chat::kMaxMessageCharacters).
    std::string chatInput;
    /// Last string pushed to the chat input line (blinking cursor diffing).
    std::string lastChatDisplay;
    /// One chat line as shown in the window: sender username + payload.
    struct ChatMessage
    {
        std::string username;
        std::string payload;
    };
    /// Rolling history of the most recent chat messages (newest at the back).
    std::vector<ChatMessage> chatMessages;
    /// Number of nexilis room messages already consumed into `chatMessages`.
    std::size_t chatMessagesConsumed = 0;
    /// Room whose messages `chatMessagesConsumed` refers to (reset on room change).
    uint64_t chatRoomId = 0;
    /// Seconds the chat window stays visible after the last received message.
    float chatVisibleTimer = 0.0f;

    /// How long the chat window stays visible after a new message arrives.
    static constexpr float kChatDisplaySeconds = 6.0f;
    /// Maximum chat lines shown at once (matches ui::Ui::kChatMaxLines).
    static constexpr int kChatMaxLines = 6;

    /// Open the chat input line (takes over keyboard input from the game).
    void openChat();
    /// Close the chat input line; sends the typed message when `send` is true.
    void closeChat(bool send);
    /// Consume new room messages from nexilis into `chatMessages`.
    void updateChatMessages();
    /// Count down the visibility timer and refresh the chat window UI.
    void updateChatWindow(float delta_time);
    void updateTeamSelectRoster();

    // --- Helpers ----------------------------------------------------------------
    void connect(const std::string& address);
    /// Start an in-process server on free ports and connect to it.
    void startSinglePlayer();
    void enterGame(const std::string& team);
    void animatePlayerHit(uint64_t playerId);
    void animatePlayerDeath(uint64_t playerId);
    void animatePlayerRespawn(uint64_t playerId);
    void retireRemotePlayerParts(RemotePlayerVisual& visual);
    void setRemotePlayerWeapon(RemotePlayerVisual& visual, const std::string& weapon,
                               const glm::vec3& position);
    void applyAudioVolume();
    void changeVolume(float delta);
    void pauseGame();
    void resumeGame();
    void openSettings();
    void closeSettings();
    void changeSetting(int row, int direction);
    void refreshSettings();
    void changeCrosshairSetting(int row, int direction);
    void dragCrosshairSlider(int row, float x);
    void loadSettings();
    void saveSettings() const;
    void openBuyMenu();
    void closeBuyMenu();
    void cleanQuit();

private:
    bool canMovePlayer() const;
    void updateMatchStartDisplay();
    std::unique_ptr<gamemode::GameMode> makeGameMode(nx3d::GameMode gameMode);
    void setupScenes();
    void syncRemotePlayerTransforms(float deltaTime);
    void syncRemoteObjects();
    void syncRemoteGameItems();
};

} // namespace nx3d::client

#endif
