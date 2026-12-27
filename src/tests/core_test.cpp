#include "abi/guest.hpp"
#include "abi/handle.hpp"
#include "app/config.hpp"
#include "game/audio.hpp"
#include "game/texture.hpp"
#include "game/texture_pack.hpp"
#include "game/widescreen.hpp"
#include "glide/glide.hpp"
#include "remaster/geometry_utils.hpp"
#include "remaster/loaders/geo_loader.hpp"
#include "remaster/loaders/gltf_loader.hpp"
#include "remaster/loaders/trk_loader.hpp"
#include "remaster/pbr_renderer.hpp"
#include "remaster/scene_bridge.hpp"
#include "win32/crt.hpp"
#include "win32/dinput.hpp"
#include "win32/file.hpp"
#include "win32/path.hpp"
#include "win32/sync.hpp"
#include "win32/system.hpp"
#include "win32/user32.hpp"
#include "win32/winmm.hpp"
#include "win32/wsock32.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL.h>

using namespace std::chrono_literals;

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

struct Game;

/* Timer globals normally exported by the generated game. */
void* dword_4DDA70 = nullptr;
void* dword_5637CC = nullptr;
void* dword_5637D8 = nullptr;
void* dword_4DB1B0 = nullptr;
void* dword_5637A0 = nullptr;

/* Audio symbols normally exported by the generated game. */
void* audio_game_thread = nullptr;

extern "C" {
void* nfsSoundSection()
{
    return nullptr;
}

void wrap_regparm2(void* game, void* function, void* argument0, std::int32_t argument1)
{
    (void)game;
    (void)function;
    (void)argument0;
    (void)argument1;
}
}

extern "C" void sub_41B250(Game& game, std::int32_t argument, void* buffer);
extern "C" std::int32_t grGlideShutdown();
extern "C" std::int32_t grTexCalcMemRequired(std::int32_t width, std::int32_t height, std::int32_t format, std::int32_t tmu);

extern "C" {
std::int32_t DirectInputCreateA_wrap(void* game, void* instance, std::int32_t version, void* directInput, void* outer);
std::int32_t CreateDevice(void* directInput, void* guid, void* device, void* outer);
std::int32_t Release(void* object);
std::int32_t EnumDevices(void* directInput, std::int32_t type, void* callback, void* reference, std::int32_t flags);
std::int32_t GetDeviceState(void* device, std::int32_t size, void* state);
std::int32_t GetDeviceData(void* device, std::int32_t size, void* data, void* count, std::int32_t flags);
std::int32_t SetDataFormat(void* device, void* format);
std::int32_t Acquire(void* device);
std::int32_t Unacquire(void* device);
std::int32_t QueryInterface(void* object, void* interfaceId, void* result);
std::int32_t CreateEffect(void* device, void* guid, void* parameters, void* effect, void* outer);
std::int32_t Start(void* effect, std::int32_t iterations, std::int32_t flags);
std::int32_t Stop(void* effect);
std::int32_t Download(void* effect);
std::int32_t Unload(void* effect);
std::int32_t processAxes(std::int32_t value);

}

void* dword_557540 = nullptr;
void* mousePositionX = nullptr;
void* mousePositionY = nullptr;
void* inControlAssignMode = nullptr;
void* inPauseMenu = nullptr;

namespace {

#if NFS_WRAPPER_GUEST64
std::mutex g_guestMutex;
std::unordered_map<void*, std::uint32_t> g_toGuest;
std::unordered_map<std::uint32_t, void*> g_toHost;
std::unordered_map<void*, bool> g_owned;
std::uint32_t g_nextGuest = 0x10000000;
#endif

bool isInvalidHandle(void* handle)
{
    return reinterpret_cast<std::intptr_t>(handle) == -1;
}

struct ExpectedEntry
{
    char name[10];
    std::int16_t car;
    std::int32_t time;
    std::int32_t mode;
};

static_assert(sizeof(ExpectedEntry) == 20, "STF entry layout");
static_assert(offsetof(ExpectedEntry, car) == 10, "STF entry car offset");
static_assert(offsetof(ExpectedEntry, time) == 12, "STF entry time offset");
static_assert(offsetof(ExpectedEntry, mode) == 16, "STF entry mode offset");

struct ExpectedRecords
{
    ExpectedEntry bestLap;
    ExpectedEntry laps[3][10];
};

static_assert(sizeof(ExpectedRecords) == 620, "STF file layout");

const std::filesystem::path TRACK_SOURCE_DIRECTORY = "./fedata/pc/stats";
const std::filesystem::path TRACK_TEXT_PATH = TRACK_SOURCE_DIRECTORY / "selftest.ssf";

}

extern "C" {

void wrap_stdcall4(void* game, void* function, void* argument0, std::int32_t argument1, std::int32_t argument2, std::int32_t argument3)
{
    (void)game;
    (void)function;
    (void)argument0;
    (void)argument1;
    (void)argument2;
    (void)argument3;
}

std::int32_t wrap_stdcall2_ret(void* game, void* function, void* argument0, void* argument1)
{
    (void)game;
    using Callback = std::int32_t (*)(void*, void*);
    return reinterpret_cast<Callback>(function)(argument0, argument1);
}

#if NFS_WRAPPER_GUEST64
std::uint32_t nfsGuestAddr(void* pointer)
{
    if (pointer == nullptr)
    {
        return 0;
    }

    const std::lock_guard lock(g_guestMutex);
    const auto found = g_toGuest.find(pointer);
    if (found != g_toGuest.end())
    {
        return found->second;
    }

    const std::uint32_t address = g_nextGuest;
    ++g_nextGuest;
    g_toGuest.emplace(pointer, address);
    g_toHost.emplace(address, pointer);
    return address;
}

void* nfsGuestPtr(std::uint32_t address)
{
    if (address == 7)
    {
        return reinterpret_cast<void*>(static_cast<std::uintptr_t>(address));
    }

    const std::lock_guard lock(g_guestMutex);
    const auto found = g_toHost.find(address);
    return found == g_toHost.end() ? nullptr : found->second;
}

void* nfsGuestFunc(std::uint32_t handle)
{
    return nfsGuestPtr(handle);
}

void* nfsGuestAlloc(std::size_t size)
{
    void* pointer = std::calloc(1, size);
    if (pointer != nullptr)
    {
        nfsGuestAddr(pointer);
        const std::lock_guard lock(g_guestMutex);
        g_owned.emplace(pointer, true);
    }
    return pointer;
}

void nfsGuestFree(std::uint32_t address)
{
    void* pointer = nullptr;
    bool owned = false;
    {
        const std::lock_guard lock(g_guestMutex);
        const auto found = g_toHost.find(address);
        if (found == g_toHost.end())
        {
            return;
        }
        pointer = found->second;
        g_toGuest.erase(pointer);
        g_toHost.erase(found);
        const auto ownedIt = g_owned.find(pointer);
        if (ownedIt != g_owned.end())
        {
            owned = true;
            g_owned.erase(ownedIt);
        }
    }
    if (owned)
    {
        std::free(pointer);
    }
}
#endif

std::int32_t fetchTrackRecords(void* gamePointer, std::int32_t trackNumber, std::int32_t clear);

void sub_41B250(Game& game, std::int32_t argument, void* buffer)
{
    (void)game;
    const char* extension = argument >= 20 ? "ssf" : "stf";
    std::snprintf(static_cast<char*>(buffer), nfs::abi::MAX_PATH, ".\\fedata\\pc\\stats\\selftest.%s", extension);
}

}

namespace {

class HandleTest : public ::testing::Test
{
protected:
    void TearDown() override
    {
        nfs::abi::HandleTable::releaseAll();
    }
};

class TrackRecordsTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        std::filesystem::create_directories(TRACK_SOURCE_DIRECTORY, error);
    }

    void TearDown() override
    {
        std::error_code error;
        std::filesystem::remove(TRACK_TEXT_PATH, error);
        std::filesystem::remove(nfs::win32::settingsDirectory() / "stats" / "selftest.stf", error);
        std::filesystem::remove(TRACK_SOURCE_DIRECTORY, error);
        std::filesystem::remove(TRACK_SOURCE_DIRECTORY.parent_path(), error);
        std::filesystem::remove(TRACK_SOURCE_DIRECTORY.parent_path().parent_path(), error);
    }

    std::array<std::byte, 64> fakeGame_{};
};

class SocketTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_EQ(WSAStartup_wrap(0x0101, nullptr), 0);
    }

    void TearDown() override
    {
        WSACleanup_wrap();
        nfs::win32::setNetworkSettings(previous_);
    }

    const nfs::win32::NetworkSettings previous_ = nfs::win32::networkSettings();
};

std::uint32_t threadStart(void* argument)
{
    auto* flag = static_cast<std::atomic<bool>*>(argument);
    flag->store(true);
    return 0;
}

bool writeTrackText()
{
    std::FILE* text = std::fopen(TRACK_TEXT_PATH.string().c_str(), "w");
    if (text == nullptr)
    {
        return false;
    }

    std::fprintf(text, "// test\n2\n// header\nBest Name\n7\n1234\n1\n");
    for (int group = 0; group < 3; ++group)
    {
        std::fprintf(text, "// group %d\n", group);
        for (int lap = 0; lap < 10; ++lap)
        {
            std::fprintf(text, "G%dLap%d\n%d\n%d\n%d\n", group, lap, group * 10 + lap, 1000 + group * 100 + lap, group);
        }
    }
    std::fclose(text);
    return true;
}

ExpectedRecords expectedRecords()
{
    ExpectedRecords expected{};
    std::snprintf(expected.bestLap.name, sizeof expected.bestLap.name, "Best Name");
    expected.bestLap.car = 7;
    expected.bestLap.time = 1234;
    expected.bestLap.mode = 1;
    for (int group = 0; group < 3; ++group)
    {
        for (int lap = 0; lap < 10; ++lap)
        {
            ExpectedEntry& entry = expected.laps[group][lap];
            std::snprintf(entry.name, sizeof entry.name, "G%dLap%d", group, lap);
            entry.car = static_cast<std::int16_t>(group * 10 + lap);
            entry.time = 1000 + group * 100 + lap;
            entry.mode = group;
        }
    }
    return expected;
}

bool readTrackBinary(std::array<std::uint8_t, sizeof(ExpectedRecords)>& binary)
{
    const std::filesystem::path path = nfs::win32::settingsDirectory() / "stats" / "selftest.stf";
    std::FILE* file = std::fopen(path.string().c_str(), "rb");
    if (file == nullptr)
    {
        return false;
    }

    const std::size_t read = std::fread(binary.data(), 1, binary.size(), file);
    std::fclose(file);
    return read == binary.size();
}

class TemporaryDirectory
{
public:
    ~TemporaryDirectory()
    {
        cleanup();
    }

    bool create()
    {
        std::error_code error;
        const std::filesystem::path tempRoot = std::filesystem::temp_directory_path(error);
        if (error || tempRoot.empty())
        {
            return false;
        }

        const std::filesystem::path canonicalRoot = std::filesystem::weakly_canonical(tempRoot, error);
        if (error || canonicalRoot.empty())
        {
            return false;
        }

#ifdef _WIN32
        const int processId = _getpid();
#else
        const int processId = static_cast<int>(getpid());
#endif
        const std::string prefix = "nfs2se-win32-test-" + std::to_string(processId) + "-";

        for (int suffix = 0; suffix < 100; ++suffix)
        {
            const std::filesystem::path candidate = canonicalRoot / (prefix + std::to_string(suffix));
            error.clear();
            if (std::filesystem::create_directory(candidate, error))
            {
                m_root = canonicalRoot;
                m_path = candidate;
                return true;
            }
            if (error)
            {
                return false;
            }
        }
        return false;
    }

    const std::filesystem::path& path() const
    {
        return m_path;
    }

    void cleanup()
    {
        if (m_path.empty())
        {
            return;
        }

        /* Recursive delete only after re-verifying that this is the direct
         * temp-root child we created. Never remove a path we cannot prove. */
        std::error_code error;
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(m_path, error);
        if (!error && canonical.parent_path() == m_root && isOwnName(canonical.filename().string()))
        {
            std::filesystem::remove_all(canonical, error);
        }
        m_path.clear();
    }

private:
    static bool isOwnName(const std::string& name)
    {
        return name.rfind("nfs2se-win32-test-", 0) == 0;
    }

    std::filesystem::path m_root;
    std::filesystem::path m_path;
};

}

TEST(TemporaryDirectoryTest, CreatesAndRemovesOnlyOwnDirectory)
{
    std::filesystem::path path;
    {
        TemporaryDirectory directory;
        ASSERT_TRUE(directory.create());
        path = directory.path();
        const std::filesystem::path tempRoot = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        EXPECT_EQ(path.parent_path(), tempRoot);
        EXPECT_EQ(path.filename().string().rfind("nfs2se-win32-test-", 0), 0);
        EXPECT_TRUE(std::filesystem::is_directory(path));
    }
    EXPECT_FALSE(std::filesystem::exists(path));
}

namespace {

class ScopedTestDirectory
{
public:
    explicit ScopedTestDirectory(const char* name)
        : m_path(name)
    {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
        std::filesystem::create_directories(m_path, error);
    }

    ~ScopedTestDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }

    const std::filesystem::path& path() const
    {
        return m_path;
    }

private:
    std::filesystem::path m_path;
};

bool writeTextFile(const std::filesystem::path& path, std::string_view text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
    {
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return file.good();
}

}

TEST(PathTest, RedirectsUserDirectories)
{
    using nfs::win32::convertPath;

    EXPECT_EQ(convertPath(".\\fedata\\pc\\save\\slot1.sav"), nfs::win32::settingsDirectory() / "save" / "slot1.sav");
    EXPECT_EQ(convertPath(".\\Fedata\\PC\\Config\\settings.ini"), nfs::win32::settingsDirectory() / "config" / "settings.ini");
    EXPECT_EQ(convertPath(".\\gamedata\\tmptrk\\replay.rpy"), nfs::win32::settingsDirectory() / "tmptrk" / "replay.rpy");
}

TEST(PathTest, PreservesGamePathCase)
{
    EXPECT_EQ(nfs::win32::convertPath(".\\gamedata\\cars\\Car.FCE"), std::filesystem::path("./gamedata/cars/Car.FCE"));
}

TEST(PathTest, ResolvesCaseInsensitiveComponents)
{
    ScopedTestDirectory directory("CaseMixedDir");
    ASSERT_TRUE(std::filesystem::is_directory(directory.path()));
    const std::filesystem::path subdir = directory.path() / "SubDir";
    ASSERT_TRUE(std::filesystem::create_directories(subdir));
    const std::filesystem::path actualFile = subdir / "MiXeD.TxT";
    ASSERT_TRUE(writeTextFile(actualFile, "case"));

    const std::filesystem::path resolved = nfs::win32::resolvePath("casemixeddir/SUBDIR/mixed.txt");
    std::error_code error;
    EXPECT_TRUE(std::filesystem::exists(resolved, error));
    EXPECT_FALSE(error);
    EXPECT_TRUE(std::filesystem::equivalent(resolved, actualFile, error));
    EXPECT_FALSE(error);
#ifndef _WIN32
    EXPECT_EQ(resolved, std::filesystem::path("CaseMixedDir/SubDir/MiXeD.TxT"));
#endif

    const std::filesystem::path missing = nfs::win32::resolvePath("casemixeddir/subdir/NewFile.DAT");
    EXPECT_EQ(missing.filename().string(), "NewFile.DAT");
    std::error_code parentError;
    EXPECT_TRUE(std::filesystem::equivalent(missing.parent_path(), actualFile.parent_path(), parentError));
    EXPECT_FALSE(parentError);
}

#ifndef _WIN32
TEST(PathTest, ExactMatchWinsOverCaseVariants)
{
    ScopedTestDirectory directory("ExactCase");
    ASSERT_TRUE(std::filesystem::is_directory(directory.path()));
    const std::filesystem::path exact = directory.path() / "foo.txt";
    ASSERT_TRUE(writeTextFile(exact, "exact"));
    ASSERT_TRUE(writeTextFile(directory.path() / "Foo.txt", "variant"));

    EXPECT_EQ(nfs::win32::resolvePath("ExactCase/foo.txt"), std::filesystem::path("ExactCase/foo.txt"));
}

TEST(PathTest, DetectsAmbiguousCaseMatches)
{
    ScopedTestDirectory directory("AmbiguousCase");
    ASSERT_TRUE(std::filesystem::is_directory(directory.path()));
    ASSERT_TRUE(writeTextFile(directory.path() / "Foo.txt", "one"));
    ASSERT_TRUE(writeTextFile(directory.path() / "FOO.TXT", "two"));

    const std::vector<std::string> matches = nfs::win32::detail::findCaseInsensitiveMatches("AmbiguousCase", "foo.txt");
    ASSERT_EQ(matches.size(), 2U);
    EXPECT_EQ(matches[0], "FOO.TXT");
    EXPECT_EQ(matches[1], "Foo.txt");
}
#endif

TEST(PathTest, FileApisAreCaseInsensitive)
{
    using namespace nfs::abi;

    ScopedTestDirectory directory("CaseApi");
    ASSERT_TRUE(std::filesystem::is_directory(directory.path()));
    const std::filesystem::path subdir = directory.path() / "SubDir";
    ASSERT_TRUE(std::filesystem::create_directories(subdir));
    const std::filesystem::path actualFile = subdir / "Data.TXT";
    ASSERT_TRUE(writeTextFile(actualFile, "hello"));

    std::string createName = "caseapi\\subdir\\data.txt";
    void* file = CreateFileA_wrap(const_cast<char*>(createName.c_str()), static_cast<std::int32_t>(GENERIC_READ), 0, nullptr, OPEN_EXISTING, 0, nullptr);
    ASSERT_FALSE(isInvalidHandle(file));
    std::array<char, 8> buffer{};
    std::uint32_t bytesRead = 0;
    EXPECT_EQ(ReadFile_wrap(file, buffer.data(), 5, &bytesRead, nullptr), 1);
    EXPECT_EQ(bytesRead, 5U);
    EXPECT_EQ(std::string_view(buffer.data(), bytesRead), "hello");
    EXPECT_EQ(CloseHandle_wrap(file), 1);

    std::string fopenName = "CASEAPI/SUBDIR/DATA.TXT";
    void* crtFile = fopen_wrap(const_cast<char*>(fopenName.c_str()), const_cast<char*>("rb"));
    ASSERT_NE(crtFile, nullptr);
    EXPECT_EQ(fclose_wrap(crtFile), 0);

    std::string findPattern = ".\\caseapi\\subdir\\*.txt";
    Win32FindData findData{};
    void* find = FindFirstFileA_wrap(const_cast<char*>(findPattern.c_str()), &findData);
    ASSERT_FALSE(isInvalidHandle(find));
    EXPECT_EQ(std::string_view(findData.fileName), "Data.TXT");
    EXPECT_EQ(FindClose_wrap(find), 1);

    std::string deleteName = ".\\CASEAPI\\SubDir\\data.TXT";
    EXPECT_EQ(DeleteFileA_wrap(const_cast<char*>(deleteName.c_str())), 1);
    std::error_code error;
    EXPECT_FALSE(std::filesystem::exists(actualFile, error));
}

TEST(PathTest, SetCurrentDirectoryIsCaseInsensitive)
{
    ScopedTestDirectory directory("CaseCwd");
    ASSERT_TRUE(std::filesystem::is_directory(directory.path()));
    ASSERT_TRUE(std::filesystem::create_directories(directory.path() / "SubDir"));

    const std::filesystem::path previous = std::filesystem::current_path();
    const std::string previousText = previous.string();
    std::string target = "casecwd\\SUBDIR";
    ASSERT_EQ(SetCurrentDirectoryA_wrap(const_cast<char*>(target.c_str())), 1);
    std::error_code error;
    EXPECT_TRUE(std::filesystem::equivalent(std::filesystem::current_path(), previous / "CaseCwd" / "SubDir", error));
    EXPECT_FALSE(error);
    ASSERT_EQ(SetCurrentDirectoryA_wrap(const_cast<char*>(previousText.c_str())), 1);
}

TEST(GlideTest, ShutdownWithoutBackendIsSafe)
{
    /* Shutdown without an active backend must not overflow the stack. */
    EXPECT_EQ(grGlideShutdown(), 0);
}

TEST(WidescreenTest, ProjectionScaleWidensHorizontalFovUpToUltrawide)
{
    EXPECT_FLOAT_EQ(nfs::game::widescreenProjectionScale(640.0F, 480.0F), 1.0F);
    EXPECT_FLOAT_EQ(nfs::game::widescreenProjectionScale(800.0F, 600.0F), 1.0F);
    EXPECT_FLOAT_EQ(nfs::game::widescreenProjectionScale(1280.0F, 720.0F), 0.75F);
    EXPECT_FLOAT_EQ(nfs::game::widescreenProjectionScale(1920.0F, 1080.0F), 0.75F);
    EXPECT_NEAR(nfs::game::widescreenProjectionScale(2400.0F, 1080.0F), 0.6F, 1e-5F);
    EXPECT_NEAR(nfs::game::widescreenProjectionScale(2560.0F, 1080.0F), 0.5625F, 1e-5F);
    EXPECT_FLOAT_EQ(nfs::game::widescreenEffectiveAspect(3840.0F, 1080.0F), 2.4F);
    EXPECT_NEAR(nfs::game::widescreenProjectionScale(3840.0F, 1080.0F), (4.0F / 3.0F) / 2.4F, 1e-5F);
}

TEST(GlideTest, TextureMemoryUsesExplicitDimensions)
{
    using namespace nfs::glide;

    EXPECT_EQ(grTexCalcMemRequired(5, 3, GR_TEXFMT_P_8, 0), 16);
    EXPECT_EQ(grTexCalcMemRequired(3, 5, GR_TEXFMT_RGB_565, 0), 32);
    EXPECT_EQ(grTexCalcMemRequired(0, 5, GR_TEXFMT_RGB_565, 0), 0);
    EXPECT_EQ(grTexCalcMemRequired(5, -1, GR_TEXFMT_P_8, 0), 0);
}

namespace {

std::vector<std::uint8_t> makeShape(
    std::uint8_t type,
    std::uint16_t width,
    std::uint16_t height,
    const std::vector<std::uint8_t>& pixels)
{
    std::vector<std::uint8_t> shape(0x10 + pixels.size(), 0);
    shape[0] = type;
    shape[4] = static_cast<std::uint8_t>(width & 0xFFu);
    shape[5] = static_cast<std::uint8_t>(width >> 8);
    shape[6] = static_cast<std::uint8_t>(height & 0xFFu);
    shape[7] = static_cast<std::uint8_t>(height >> 8);
    std::copy(pixels.begin(), pixels.end(), shape.begin() + 0x10);
    return shape;
}

std::uint16_t readWord(const std::vector<std::uint8_t>& data, std::size_t offset)
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(data[offset]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[offset + 1]) << 8));
}

void writeWord(std::vector<std::uint8_t>& data, std::size_t offset, std::uint16_t value)
{
    data[offset] = static_cast<std::uint8_t>(value & 0xFFu);
    data[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

void writeDword(std::vector<std::uint8_t>& data, std::size_t offset, std::uint32_t value)
{
    data[offset] = static_cast<std::uint8_t>(value & 0xFFu);
    data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    data[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
    data[offset + 3] = static_cast<std::uint8_t>(value >> 24);
}

}

TEST(TextureConversionTest, PreservesNativeDimensionsAnd16BitPixels)
{
    std::vector<std::uint8_t> sourcePixels(3 * 2 * 2, 0);
    writeWord(sourcePixels, 0, 0x07C0);
    writeWord(sourcePixels, 2, 0x8000);
    std::vector<std::uint8_t> source = makeShape(0x78, 3, 2, sourcePixels);
    std::vector<std::uint8_t> destination(0x14 + 3 * 2 * 2, 0);

    const nfs::game::ShapeConversion result = nfs::game::convertGlideShape(
        destination.data(), source.data(), nullptr, false);

    EXPECT_EQ(result.width, 3U);
    EXPECT_EQ(result.height, 2U);
    EXPECT_TRUE(result.transparent);
    EXPECT_EQ(readWord(destination, 4), 3);
    EXPECT_EQ(readWord(destination, 6), 2);
    EXPECT_EQ(readWord(destination, 0x10), 0);
    EXPECT_EQ(readWord(destination, 0x12), 0xC000);
}

TEST(TextureConversionTest, Converts32BitShapesAndTransparencyKeys)
{
    std::vector<std::uint8_t> sourcePixels(2 * 2 * 4, 0);
    writeDword(sourcePixels, 0, 0x10203040);
    writeDword(sourcePixels, 4, 0);
    writeDword(sourcePixels, 8, 0xFF00F800);
    writeDword(sourcePixels, 12, 0);
    std::vector<std::uint8_t> source = makeShape(0x7D, 2, 2, sourcePixels);
    std::vector<std::uint8_t> destination(0x14 + 2 * 2 * 2, 0);

    const nfs::game::ShapeConversion result = nfs::game::convertGlideShape(
        destination.data(), source.data(), nullptr, false);

    EXPECT_TRUE(result.transparent);
    EXPECT_EQ(readWord(destination, 0x10), 0x1234);
    EXPECT_EQ(readWord(destination, 0x12), 0xF000);
    EXPECT_EQ(readWord(destination, 0x14), 0);
    EXPECT_EQ(readWord(destination, 0x16), 0xF000);
}

TEST(TextureConversionTest, KeepsPalettedIndicesOrUsesPalette)
{
    const std::vector<std::uint8_t> sourcePixels = {0x05, 0xFF};
    const std::vector<std::uint8_t> source = makeShape(0x7B, 2, 1, sourcePixels);

    std::vector<std::uint8_t> indexDestination(0x14 + 2 * 2, 0);
    nfs::game::ShapeConversion result = nfs::game::convertGlideShape(
        indexDestination.data(), source.data(), nullptr, true);
    EXPECT_TRUE(result.transparent);
    EXPECT_EQ(indexDestination[0x10], 0x05);
    EXPECT_EQ(indexDestination[0x11], 0xFF);

    std::vector<std::uint8_t> palette(256 * 4, 0);
    palette[5 * 4] = 0x20;
    palette[5 * 4 + 1] = 0x40;
    palette[5 * 4 + 2] = 0x80;
    std::vector<std::uint8_t> colorDestination(0x14 + 2 * 2, 0);
    result = nfs::game::convertGlideShape(
        colorDestination.data(), source.data(), palette.data(), false);
    EXPECT_TRUE(result.transparent);
    EXPECT_EQ(readWord(colorDestination, 0x10), 0xC104);
    EXPECT_EQ(readWord(colorDestination, 0x12), 0);
}

namespace {

struct EnumerationContext
{
    int calls = 0;
    int limit = 0;
};

std::int32_t enumerateDevice(void* instance, void* reference)
{
    auto* context = static_cast<EnumerationContext*>(reference);
    auto* words = static_cast<std::uint32_t*>(instance);
    EXPECT_EQ(words[0], 0U);
    EXPECT_EQ(words[1], 0x6F1D2B70U);
    EXPECT_EQ(words[2], static_cast<std::uint32_t>(context->calls));
    ++context->calls;
    return context->calls < context->limit ? 1 : 0;
}

}

class DInputTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        nfs::win32::joystickConfig() = nfs::win32::JoystickConfig{};
    }

    void TearDown() override
    {
        nfs::win32::joystickConfig() = nfs::win32::JoystickConfig{};
        dword_557540 = nullptr;
        mousePositionX = nullptr;
        mousePositionY = nullptr;
        inControlAssignMode = nullptr;
        inPauseMenu = nullptr;
    }
};

TEST_F(DInputTest, ForceConversions)
{
    using nfs::win32::dinput_detail::convertDuration;
    using nfs::win32::dinput_detail::convertForce;

    EXPECT_EQ(convertForce(0), 0);
    EXPECT_EQ(convertForce(10000), 32767);
    EXPECT_EQ(convertForce(20000), 32767);
    EXPECT_EQ(convertForce(5000), 16383);
    EXPECT_EQ(convertForce(-5000), -16383);

    EXPECT_EQ(convertDuration(999), 0U);
    EXPECT_EQ(convertDuration(1000), 1U);
    EXPECT_EQ(convertDuration(2500), 2U);
    EXPECT_EQ(convertDuration(SDL_HAPTIC_INFINITY), SDL_HAPTIC_INFINITY);
}

TEST_F(DInputTest, AccelerometerAxisConversion)
{
    using nfs::win32::dinput_detail::accelerometerAxisValues;

    constexpr float gravity = 9.80665F;
    EXPECT_EQ(
        accelerometerAxisValues({0.0F, gravity, 0.0F}, 0),
        (std::array<std::int16_t, 3>{0, 32767, 0}));
    EXPECT_EQ(
        accelerometerAxisValues({0.0F, gravity, 0.0F}, 90),
        (std::array<std::int16_t, 3>{32767, 0, 0}));
    EXPECT_EQ(
        accelerometerAxisValues({gravity, 0.0F, 0.0F}, 180),
        (std::array<std::int16_t, 3>{32767, 0, 0}));
    EXPECT_EQ(
        accelerometerAxisValues({0.0F, gravity, 0.0F}, 270),
        (std::array<std::int16_t, 3>{-32767, 0, 0}));
    EXPECT_EQ(
        accelerometerAxisValues({gravity, 0.0F, 0.0F}, 0),
        (std::array<std::int16_t, 3>{-32767, 0, 0}));
    EXPECT_EQ(
        accelerometerAxisValues({0.0F, -2.0F * gravity, 2.0F * gravity}, 0),
        (std::array<std::int16_t, 3>{0, -32767, 32767}));
}

TEST_F(DInputTest, EnumeratesTwoJoysticks)
{
    std::uint32_t directInput = 0;
    ASSERT_EQ(DirectInputCreateA_wrap(nullptr, nullptr, 0x500, &directInput, nullptr), 0);
    ASSERT_NE(directInput, 0U);

    EnumerationContext context;
    context.limit = 100;
    void* root = nfsGuestPtr(directInput);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(EnumDevices(root, 4, reinterpret_cast<void*>(&enumerateDevice), &context, 1), 0);
    EXPECT_EQ(context.calls, 2);

    context.calls = 0;
    context.limit = 1;
    EXPECT_EQ(EnumDevices(root, 4, reinterpret_cast<void*>(&enumerateDevice), &context, 1), 0);
    EXPECT_EQ(context.calls, 1);

    EXPECT_EQ(Release(root), 0);
}

TEST_F(DInputTest, MouseDeviceLifecycle)
{
    std::uint32_t directInput = 0;
    ASSERT_EQ(DirectInputCreateA_wrap(nullptr, nullptr, 0x500, &directInput, nullptr), 0);
    ASSERT_NE(directInput, 0U);

    const std::array<std::uint32_t, 4> guid{0x6F1D2B60u, 0x11CFD5A0u, 0x4544C7BFu, 0x5453u};
    void* root = nfsGuestPtr(directInput);
    ASSERT_NE(root, nullptr);

    std::uint32_t deviceHandle = 0;
    ASSERT_EQ(CreateDevice(root, const_cast<std::uint32_t*>(guid.data()), &deviceHandle, nullptr), 0);
    ASSERT_NE(deviceHandle, 0U);
    void* device = nfsGuestPtr(deviceHandle);
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(SetDataFormat(device, nullptr), 0);
    EXPECT_EQ(Acquire(device), 0);
    EXPECT_EQ(Unacquire(device), 0);

    std::array<std::uint32_t, 20> state{};
    EXPECT_EQ(GetDeviceState(device, static_cast<std::int32_t>(sizeof(state)), state.data()), 0);
    for (std::size_t i = 0; i < 8; ++i)
    {
        EXPECT_EQ(state[i], 0x8000U);
    }
    for (std::size_t i = 8; i < 12; ++i)
    {
        EXPECT_EQ(state[i], 0xFFFFFFFFU);
    }
    for (std::size_t i = 12; i < state.size(); ++i)
    {
        EXPECT_EQ(state[i], 0U);
    }

    std::uint32_t gameX = 100;
    std::uint32_t gameY = 200;
    mousePositionX = &gameX;
    mousePositionY = &gameY;

    std::array<std::uint32_t, 16> data{};
    std::uint32_t count = 4;
    EXPECT_EQ(GetDeviceData(device, 16, data.data(), &count, 0), 0);
    EXPECT_EQ(count, 4U);
    EXPECT_EQ(data[0], 0U);
    EXPECT_EQ(data[4], 4U);
    EXPECT_EQ(data[8], 12U);
    EXPECT_EQ(data[12], 8U);

    EXPECT_EQ(GetDeviceData(device, 16, data.data(), &count, 0), 0);
    EXPECT_EQ(count, 4U);

    gameX = 150;
    EXPECT_EQ(GetDeviceData(device, 16, data.data(), &count, 0), 0);
    EXPECT_EQ(Release(device), 0);
    EXPECT_EQ(Release(root), 0);
}

TEST_F(DInputTest, AppliesTouchDeltaToGameCursor)
{
    std::uint32_t directInput = 0;
    ASSERT_EQ(DirectInputCreateA_wrap(nullptr, nullptr, 0x500, &directInput, nullptr), 0);
    ASSERT_NE(directInput, 0U);

    const std::array<std::uint32_t, 4> guid{0x6F1D2B60u, 0x11CFD5A0u, 0x4544C7BFu, 0x5453u};
    void* root = nfsGuestPtr(directInput);
    ASSERT_NE(root, nullptr);

    std::uint32_t deviceHandle = 0;
    ASSERT_EQ(CreateDevice(root, const_cast<std::uint32_t*>(guid.data()), &deviceHandle, nullptr), 0);
    ASSERT_NE(deviceHandle, 0U);
    void* device = nfsGuestPtr(deviceHandle);
    ASSERT_NE(device, nullptr);

    std::uint32_t gameX = 100;
    std::uint32_t gameY = 200;
    mousePositionX = &gameX;
    mousePositionY = &gameY;

    std::array<std::uint32_t, 16> data{};
    std::uint32_t count = 4;
    EXPECT_EQ(GetDeviceData(device, 16, data.data(), &count, 0), 0);
    EXPECT_EQ(data[1], 0U);

    SDL_Event down{};
    down.type = SDL_EVENT_FINGER_DOWN;
    down.tfinger.touchID = 7U;
    down.tfinger.fingerID = 11U;
    down.tfinger.windowID = 42U;
    ASSERT_TRUE(nfs::win32::touch_detail::processTouchEvent(down, true));

    SDL_Event motion{};
    motion.type = SDL_EVENT_FINGER_MOTION;
    motion.tfinger.touchID = 7U;
    motion.tfinger.fingerID = 11U;
    motion.tfinger.windowID = 42U;
    motion.tfinger.dx = 0.1F;
    motion.tfinger.dy = -0.05F;
    ASSERT_TRUE(nfs::win32::touch_detail::processTouchEvent(motion, true));

    EXPECT_EQ(GetDeviceData(device, 16, data.data(), &count, 0), 0);
    EXPECT_EQ(data[1], 64U);
    EXPECT_EQ(data[5], static_cast<std::uint32_t>(-24));
    gameX = 164;
    gameY = 176;

    motion.tfinger.dx = 10.0F;
    motion.tfinger.dy = -10.0F;
    ASSERT_TRUE(nfs::win32::touch_detail::processTouchEvent(motion, true));
    EXPECT_EQ(GetDeviceData(device, 16, data.data(), &count, 0), 0);
    EXPECT_EQ(data[1], 476U);
    EXPECT_EQ(data[5], static_cast<std::uint32_t>(-176));

    SDL_Event canceled{};
    canceled.type = SDL_EVENT_FINGER_CANCELED;
    canceled.tfinger.touchID = 7U;
    canceled.tfinger.fingerID = 11U;
    canceled.tfinger.windowID = 42U;
    ASSERT_TRUE(nfs::win32::touch_detail::processTouchEvent(canceled, true));
    EXPECT_FALSE(nfs::win32::consumeTouchDelta().active);

    EXPECT_EQ(Release(device), 0);
    EXPECT_EQ(Release(root), 0);
}

TEST_F(DInputTest, EffectLifecycleAndQueryInterface)
{
    std::uint32_t directInput = 0;
    ASSERT_EQ(DirectInputCreateA_wrap(nullptr, nullptr, 0x500, &directInput, nullptr), 0);
    void* root = nfsGuestPtr(directInput);
    ASSERT_NE(root, nullptr);

    const std::array<std::uint32_t, 4> mouseGuid{0x6F1D2B60u, 0x11CFD5A0u, 0x4544C7BFu, 0x5453u};
    std::uint32_t deviceHandle = 0;
    ASSERT_EQ(CreateDevice(root, const_cast<std::uint32_t*>(mouseGuid.data()), &deviceHandle, nullptr), 0);
    void* device = nfsGuestPtr(deviceHandle);
    ASSERT_NE(device, nullptr);

    std::uint32_t queriedDevice = 0;
    EXPECT_EQ(QueryInterface(device, nullptr, &queriedDevice), 0);
    EXPECT_EQ(queriedDevice, deviceHandle);

    /* The extra QueryInterface reference must keep the object alive after the
     * original reference is released. */
    EXPECT_EQ(Release(device), 0);
    EXPECT_NE(nfsGuestPtr(queriedDevice), nullptr);
    EXPECT_EQ(Release(nfsGuestPtr(queriedDevice)), 0);
#if NFS_WRAPPER_GUEST64
    EXPECT_EQ(nfsGuestPtr(queriedDevice), nullptr);
#endif

    deviceHandle = 0;
    ASSERT_EQ(CreateDevice(root, const_cast<std::uint32_t*>(mouseGuid.data()), &deviceHandle, nullptr), 0);
    device = nfsGuestPtr(deviceHandle);
    ASSERT_NE(device, nullptr);

    const std::array<std::uint32_t, 4> effectGuid{0x13541C22u, 0x11D08E33u, 0xA000D09Au, 0x356EA0C9u};
    std::array<std::uint32_t, 13> parameters{};
    parameters[0] = 52;
    parameters[2] = 1000;
    std::uint32_t effectHandle = 0;
    ASSERT_EQ(CreateEffect(device, const_cast<std::uint32_t*>(effectGuid.data()), parameters.data(), &effectHandle, nullptr), 0);
    ASSERT_NE(effectHandle, 0U);
    void* effect = nfsGuestPtr(effectHandle);
    ASSERT_NE(effect, nullptr);

    EXPECT_EQ(Start(effect, 1, 0), 0);
    EXPECT_EQ(Stop(effect), 0);
    EXPECT_EQ(Download(effect), 0);
    EXPECT_EQ(Unload(effect), 0);
    EXPECT_EQ(Release(effect), 0);
    EXPECT_EQ(Release(device), 0);
    EXPECT_EQ(Release(root), 0);
}

TEST_F(DInputTest, ReleasingDeviceDestroysOwnedEffects)
{
    std::uint32_t directInput = 0;
    ASSERT_EQ(DirectInputCreateA_wrap(nullptr, nullptr, 0x500, &directInput, nullptr), 0);
    void* root = nfsGuestPtr(directInput);
    ASSERT_NE(root, nullptr);

    const std::array<std::uint32_t, 4> mouseGuid{0x6F1D2B60u, 0x11CFD5A0u, 0x4544C7BFu, 0x5453u};
    std::uint32_t deviceHandle = 0;
    ASSERT_EQ(CreateDevice(root, const_cast<std::uint32_t*>(mouseGuid.data()), &deviceHandle, nullptr), 0);
    void* device = nfsGuestPtr(deviceHandle);
    ASSERT_NE(device, nullptr);

    const std::array<std::uint32_t, 4> effectGuid{0x13541C22u, 0x11D08E33u, 0xA000D09Au, 0x356EA0C9u};
    std::array<std::uint32_t, 13> parameters{};
    parameters[0] = 52;
    parameters[2] = 1000;
    std::uint32_t effectHandle = 0;
    ASSERT_EQ(CreateEffect(device, const_cast<std::uint32_t*>(effectGuid.data()), parameters.data(), &effectHandle, nullptr), 0);
    ASSERT_NE(effectHandle, 0U);
    void* effect = nfsGuestPtr(effectHandle);
    ASSERT_NE(effect, nullptr);

    /* Releasing the device owns and destroys effects that the game left alive. */
    EXPECT_EQ(Release(device), 0);
#if NFS_WRAPPER_GUEST64
    EXPECT_EQ(nfsGuestPtr(effectHandle), nullptr);
#endif
    EXPECT_EQ(Release(effect), 0);
    EXPECT_EQ(Release(root), 0);
}

TEST_F(DInputTest, ProcessAxesMatchesMiddleDeadzoneAndFullAxis)
{
    std::array<std::int32_t, 28> axes{};
    dword_557540 = axes.data();

    axes[0] = 0x6000;
    EXPECT_EQ(processAxes(0x0000684E), 80);
    EXPECT_EQ(processAxes(0x000098B2), 0);

    axes[0] = 0x9000;
    EXPECT_EQ(processAxes(0x0000684E), 0);
    EXPECT_EQ(processAxes(0x000098B2), 39);

    axes[0] = 0x2000;
    EXPECT_EQ(processAxes(0x0000144A), 45);
    EXPECT_EQ(processAxes(0x00004A14), 255);

    nfs::win32::joystickConfig().applyDeadzone = true;
    axes[0] = 0x6000;
    EXPECT_EQ(processAxes(0x0000684E), 26);
}

TEST_F(HandleTest, ManualResetEvent)
{
    using namespace nfs::abi;

    void* event = CreateEventA_wrap(nullptr, 1, 0, nullptr);
    ASSERT_NE(event, nullptr);
    EXPECT_EQ(WaitForMultipleObjects_wrap(1, &event, 0, 0), static_cast<std::int32_t>(WAIT_TIMEOUT));
    EXPECT_EQ(SetEvent_wrap(event), 1);
    EXPECT_EQ(WaitForMultipleObjects_wrap(1, &event, 0, 0), 0);
    EXPECT_EQ(WaitForMultipleObjects_wrap(1, &event, 0, 0), 0);
    EXPECT_EQ(CloseHandle_wrap(event), 1);
}

TEST_F(HandleTest, AutomaticResetEvent)
{
    using namespace nfs::abi;

    void* event = CreateEventA_wrap(nullptr, 0, 1, nullptr);
    ASSERT_NE(event, nullptr);
    EXPECT_EQ(WaitForMultipleObjects_wrap(1, &event, 0, 1000), 0);
    EXPECT_EQ(WaitForMultipleObjects_wrap(1, &event, 0, 0), static_cast<std::int32_t>(WAIT_TIMEOUT));
    EXPECT_EQ(CloseHandle_wrap(event), 1);
}

TEST_F(HandleTest, ThreadStartsPausedAndResumes)
{
    std::atomic<bool> started{false};
    std::uint32_t threadId = 0;
    void* thread = CreateThread_wrap(nullptr, 0, reinterpret_cast<void*>(threadStart), &started, 0x4, &threadId);
    ASSERT_NE(thread, nullptr);
    EXPECT_NE(threadId, 0U);
    EXPECT_FALSE(started.load());

    EXPECT_EQ(ResumeThread_wrap(thread), 0);
    for (int attempt = 0; attempt < 100 && !started.load(); ++attempt)
    {
        Delay_wrap(10);
    }
    EXPECT_TRUE(started.load());
    EXPECT_EQ(CloseHandle_wrap(thread), 1);
}

TEST(SyncTest, TryEnterCriticalSectionReportsContention)
{
    nfs::abi::CriticalSection section{};
    ASSERT_EQ(InitializeCriticalSection_wrap(&section), 1);
    ASSERT_EQ(TryEnterCriticalSection_wrap(&section), 1);

    std::atomic<std::int32_t> result{-1};
    std::thread contender([&]() {
        result.store(TryEnterCriticalSection_wrap(&section));
        if (result.load() == 1)
        {
            LeaveCriticalSection_wrap(&section);
        }
    });
    contender.join();
    EXPECT_EQ(result.load(), 0);

    EXPECT_EQ(LeaveCriticalSection_wrap(&section), 1);
    std::thread reentrant([&]() {
        result.store(TryEnterCriticalSection_wrap(&section));
        if (result.load() == 1)
        {
            LeaveCriticalSection_wrap(&section);
        }
    });
    reentrant.join();
    EXPECT_EQ(result.load(), 1);
    EXPECT_EQ(DeleteCriticalSection_wrap(&section), 1);
}

TEST_F(HandleTest, FileReadWriteMap)
{
    using namespace nfs::abi;

    const std::filesystem::path path = nfs::win32::settingsDirectory() / "save" / "slot1.sav";
    const std::string pathText = path.string();
    void* file = CreateFileA_wrap(const_cast<char*>(pathText.c_str()), static_cast<std::int32_t>(GENERIC_READ | GENERIC_WRITE), 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    ASSERT_FALSE(isInvalidHandle(file));

    const std::array<std::byte, 4> data{std::byte{'N'}, std::byte{'F'}, std::byte{'S'}, std::byte{'2'}};
    std::uint32_t written = 0;
    EXPECT_EQ(WriteFile_wrap(file, const_cast<std::byte*>(data.data()), static_cast<std::int32_t>(data.size()), &written, nullptr), 1);
    EXPECT_EQ(written, data.size());
    EXPECT_EQ(SetFilePointer_wrap(file, 0, nullptr, 0), 0);

    std::array<std::byte, 4> read{};
    std::uint32_t readCount = 0;
    EXPECT_EQ(ReadFile_wrap(file, read.data(), static_cast<std::int32_t>(read.size()), &readCount, nullptr), 1);
    EXPECT_EQ(readCount, data.size());
    EXPECT_TRUE(read == data);

    EXPECT_EQ(SetFilePointer_wrap(file, 2, nullptr, 0), 2);
    EXPECT_EQ(SetEndOfFile_wrap(file), 1);
    EXPECT_EQ(GetFileSize_wrap(file, nullptr), 2);
    EXPECT_EQ(CloseHandle_wrap(file), 1);

    file = CreateFileA_wrap(const_cast<char*>(pathText.c_str()), static_cast<std::int32_t>(GENERIC_READ), 0, nullptr, OPEN_EXISTING, 0, nullptr);
    ASSERT_FALSE(isInvalidHandle(file));
    void* mapping = CreateFileMappingA_wrap(file, nullptr, static_cast<std::int32_t>(PAGE_READONLY), 0, 0, nullptr);
    ASSERT_NE(mapping, nullptr);
    auto* view = static_cast<std::byte*>(MapViewOfFile_wrap(mapping, static_cast<std::int32_t>(FILE_MAP_READ), 0, 0, 0));
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view[0], std::byte{'N'});
    EXPECT_EQ(view[1], std::byte{'F'});
    EXPECT_EQ(UnmapViewOfFile_wrap(view), 1);
    EXPECT_EQ(CloseHandle_wrap(mapping), 1);
    EXPECT_EQ(CloseHandle_wrap(file), 1);
}

TEST_F(HandleTest, FindFirstFile)
{
    using namespace nfs::abi;

    const std::filesystem::path path = nfs::win32::settingsDirectory() / "save" / "find1.tmp";
    const std::string pathText = path.string();
    void* file = CreateFileA_wrap(const_cast<char*>(pathText.c_str()), static_cast<std::int32_t>(GENERIC_WRITE), 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    ASSERT_FALSE(isInvalidHandle(file));
    EXPECT_EQ(CloseHandle_wrap(file), 1);

    Win32FindData data{};
    void* find = FindFirstFileA_wrap(const_cast<char*>(".\\fedata\\pc\\save\\*.tmp"), &data);
    ASSERT_FALSE(isInvalidHandle(find));
    EXPECT_EQ(std::string_view(data.fileName), "find1.tmp");
    EXPECT_EQ(FindNextFileA_wrap(find, &data), 0);
    EXPECT_EQ(FindClose_wrap(find), 1);
}

TEST_F(TrackRecordsTest, ReadsSsfAndWritesStf)
{
    ASSERT_TRUE(writeTrackText());

    ASSERT_EQ(fetchTrackRecords(fakeGame_.data(), 0, 0), 0);

    std::array<std::uint8_t, sizeof(ExpectedRecords)> binary{};
    ASSERT_TRUE(readTrackBinary(binary));
    const ExpectedRecords expected = expectedRecords();
    EXPECT_TRUE(std::memcmp(binary.data(), &expected, sizeof expected) == 0);
}

TEST_F(TrackRecordsTest, ClearWritesZeroedFile)
{
    ASSERT_EQ(fetchTrackRecords(fakeGame_.data(), 0, 1), 0);

    std::array<std::uint8_t, sizeof(ExpectedRecords)> binary{};
    ASSERT_TRUE(readTrackBinary(binary));
    EXPECT_TRUE(std::all_of(binary.begin(), binary.end(), [](std::uint8_t value) { return value == 0; }));
}

TEST_F(SocketTest, Helpers)
{
    const std::uint16_t networkValue = static_cast<std::uint16_t>(htons_wrap(0x1234));
    const auto* networkBytes = reinterpret_cast<const std::uint8_t*>(&networkValue);
    EXPECT_EQ(networkBytes[0], 0x12);
    EXPECT_EQ(networkBytes[1], 0x34);

    const std::int32_t loopback = inet_addr_wrap(const_cast<char*>("127.0.0.1"));
    void* dotted = inet_ntoa_wrap(loopback);
    ASSERT_NE(dotted, nullptr);
    EXPECT_EQ(std::string_view(static_cast<const char*>(dotted)), "127.0.0.1");

    char hostName[256] = {};
    EXPECT_EQ(gethostname_wrap(hostName, static_cast<std::int32_t>(sizeof hostName)), 0);
    EXPECT_NE(hostName[0], '\0');

    void* hostentPointer = gethostbyname_wrap(const_cast<char*>("localhost"));
    ASSERT_NE(hostentPointer, nullptr);
    auto* hostent = static_cast<nfs::abi::WinHostent*>(hostentPointer);
    EXPECT_EQ(hostent->addressType, 2);
    EXPECT_EQ(hostent->length, 4);
    const auto* hostentName = static_cast<const char*>(nfsGuestPtr(hostent->name));
    ASSERT_NE(hostentName, nullptr);
    EXPECT_NE(hostentName[0], '\0');
    const auto* addressHandles = static_cast<const std::uint32_t*>(nfsGuestPtr(hostent->addressList));
    ASSERT_NE(addressHandles, nullptr);
    ASSERT_NE(addressHandles[0], 0U);
    const auto* addressBytes = static_cast<const std::uint8_t*>(nfsGuestPtr(addressHandles[0]));
    ASSERT_NE(addressBytes, nullptr);
    std::uint32_t resolvedAddress = 0;
    std::memcpy(&resolvedAddress, addressBytes, sizeof resolvedAddress);
    EXPECT_EQ(resolvedAddress, static_cast<std::uint32_t>(loopback));
}

TEST_F(SocketTest, ShutdownClosesOpenSockets)
{
    const std::int32_t socket = socket_wrap(2, 1, 6);
    ASSERT_GE(socket, 0);

    nfs::win32::shutdownNetworking();

    EXPECT_EQ(closesocket_wrap(socket), -1);
    EXPECT_EQ(closesocket_wrap(socket), -1);
}

TEST(WinMMTest, ShutdownEndsActivePeriods)
{
    EXPECT_EQ(timeBeginPeriod_wrap(1), 0);
    EXPECT_EQ(timeBeginPeriod_wrap(1), 0);
    EXPECT_EQ(timeEndPeriod_wrap(1), 0);

    nfs::win32::shutdownWinMM();
    nfs::win32::shutdownWinMM();
}

TEST(AudioTest, StopWithoutStartIsSafe)
{
    nfs::game::shutdownAudio();
    nfs::game::shutdownAudio();
}

TEST_F(SocketTest, TcpLoopback)
{
    const std::int32_t listener = socket_wrap(2, 1, 6);
    ASSERT_GE(listener, 0);

    nfs::abi::WinSockAddrIn bindAddress{};
    bindAddress.family = 2;
    ASSERT_EQ(bind_wrap(listener, &bindAddress, static_cast<std::int32_t>(sizeof bindAddress)), 0);
    ASSERT_EQ(listen_wrap(listener, 1), 0);

    nfs::abi::WinSockAddrIn boundAddress{};
    std::uint32_t boundLength = static_cast<std::uint32_t>(sizeof boundAddress);
    ASSERT_EQ(getsockname_wrap(listener, &boundAddress, &boundLength), 0);
    EXPECT_EQ(boundLength, sizeof boundAddress);
    const std::uint16_t boundPort = static_cast<std::uint16_t>(htons_wrap(boundAddress.port));
    ASSERT_NE(boundPort, 0);

    nfs::win32::NetworkSettings settings = previous_;
    settings.port = boundPort;
    nfs::win32::setNetworkSettings(settings);

    const std::int32_t loopback = inet_addr_wrap(const_cast<char*>("127.0.0.1"));
    nfs::abi::WinSockAddrIn serverAddress{};
    serverAddress.family = 2;
    serverAddress.address = static_cast<std::uint32_t>(loopback);

    const std::int32_t client = socket_wrap(2, 1, 6);
    ASSERT_GE(client, 0);
    ASSERT_EQ(connect_wrap(client, &serverAddress, static_cast<std::int32_t>(sizeof serverAddress)), 0);

    nfs::abi::WinFdSet readSet{};
    readSet.count = 1;
    readSet.array[0] = static_cast<std::uint32_t>(listener);
    ASSERT_EQ(select_wrap(0, &readSet, nullptr, nullptr, nullptr), 1);
    EXPECT_EQ(readSet.count, 1U);
    EXPECT_EQ(readSet.array[0], static_cast<std::uint32_t>(listener));
    EXPECT_EQ(WSAFDIsSet_wrap(listener, &readSet), 1);
    EXPECT_EQ(WSAFDIsSet_wrap(client, &readSet), 0);

    nfs::abi::WinSockAddrIn peerAddress{};
    std::uint32_t peerLength = static_cast<std::uint32_t>(sizeof peerAddress);
    const std::int32_t server = accept_wrap(listener, &peerAddress, &peerLength);
    ASSERT_GE(server, 0);

    char payload[] = "ping";
    EXPECT_EQ(send_wrap(client, payload, 4, 0), 4);

    readSet = {};
    readSet.count = 1;
    readSet.array[0] = static_cast<std::uint32_t>(server);
    ASSERT_EQ(select_wrap(0, &readSet, nullptr, nullptr, nullptr), 1);

    char received[8] = {};
    EXPECT_EQ(recv_wrap(server, received, static_cast<std::int32_t>(sizeof received), 0), 4);
    EXPECT_EQ(std::string_view(received, 4), "ping");

    std::uint32_t nonBlocking = 1;
    EXPECT_EQ(ioctlsocket_wrap(client, static_cast<std::int32_t>(0x8004667Eu), &nonBlocking), 0);
    EXPECT_EQ(setsockopt_wrap(client, 6, 1, &nonBlocking, static_cast<std::int32_t>(sizeof nonBlocking)), 0);

    EXPECT_EQ(closesocket_wrap(server), 0);
    EXPECT_EQ(closesocket_wrap(client), 0);
    EXPECT_EQ(closesocket_wrap(listener), 0);
}

TEST(SystemInfoTest, Queries)
{
    nfs::abi::SystemInfo info{};
    EXPECT_EQ(GetSystemInfo_wrap(&info), 1);
    EXPECT_NE(info.pageSize, 0U);
    EXPECT_NE(info.numberOfProcessors, 0U);

    nfs::abi::MemoryStatus status{};
    EXPECT_EQ(GlobalMemoryStatus_wrap(&status), 1);
    EXPECT_EQ(status.length, sizeof(status));

    nfs::abi::TimeCaps caps{};
    EXPECT_EQ(timeGetDevCaps_wrap(&caps, sizeof(caps)), 0);
    EXPECT_NE(caps.periodMin, 0U);

    std::int32_t storedTime = 0;
    EXPECT_EQ(time_wrap(&storedTime), storedTime);
}

TEST(WindowMessageTest, DestroyWindowPostsWmDestroy)
{
    ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS));
    EXPECT_EQ(DestroyWindow_wrap(nullptr), 1);

    nfs::abi::Msg message{};
    EXPECT_EQ(GetMessageA_wrap(&message, nullptr, 0, 0), 1);
    EXPECT_EQ(message.message, nfs::abi::WM_DESTROY);
    EXPECT_EQ(DefWindowProcA_wrap(nullptr, static_cast<std::int32_t>(nfs::abi::WM_DESTROY), 0, 0), 0);

    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

TEST(WindowMessageTest, AltEnterIsConsumedForAllAltKeysAndRepeats)
{
    ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS));

    struct Case
    {
        std::uint32_t modifiers;
        bool repeat;
    };
    constexpr std::array<Case, 4> CASES{{
        {SDL_KMOD_LALT, false},
        {SDL_KMOD_RALT, false},
        {SDL_KMOD_LALT, true},
        {SDL_KMOD_RALT, true},
    }};

    for (const Case& testCase : CASES)
    {
        SDL_Event altEnter{};
        altEnter.type = SDL_EVENT_KEY_DOWN;
        altEnter.key.key = SDLK_RETURN;
        altEnter.key.scancode = SDL_SCANCODE_RETURN;
        altEnter.key.mod = static_cast<SDL_Keymod>(testCase.modifiers);
        altEnter.key.repeat = testCase.repeat;
        ASSERT_TRUE(SDL_PushEvent(&altEnter));

        SDL_Event letter{};
        letter.type = SDL_EVENT_KEY_DOWN;
        letter.key.key = SDLK_A;
        letter.key.scancode = SDL_SCANCODE_A;
        ASSERT_TRUE(SDL_PushEvent(&letter));

        nfs::abi::Msg message{};
        ASSERT_EQ(GetMessageA_wrap(&message, nullptr, 0, 0), 1);
        EXPECT_EQ(message.message, nfs::abi::WM_KEYDOWN);
        EXPECT_EQ(message.wParam, static_cast<std::uint32_t>('A'));
    }

    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

TEST(WindowMessageTest, EscapeGeneratesKeyDownAndChar)
{
    ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS));
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    SDL_Event escape{};
    escape.type = SDL_EVENT_KEY_DOWN;
    escape.key.key = SDLK_ESCAPE;
    escape.key.scancode = SDL_SCANCODE_ESCAPE;
    ASSERT_TRUE(SDL_PushEvent(&escape));

    nfs::abi::Msg message{};
    ASSERT_EQ(GetMessageA_wrap(&message, nullptr, 0, 0), 1);
    EXPECT_EQ(message.message, nfs::abi::WM_KEYDOWN);
    EXPECT_EQ(message.wParam, 0x1BU);
    EXPECT_EQ(message.lParam, 0x00010001U);

    message = {};
    ASSERT_EQ(GetMessageA_wrap(&message, nullptr, 0, 0), 1);
    EXPECT_EQ(message.message, nfs::abi::WM_CHAR);
    EXPECT_EQ(message.wParam, 0x1BU);
    EXPECT_EQ(message.lParam, 0x00010001U);

    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

class TouchInputTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS));
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        nfs::win32::shutdownUser32();
    }

    void TearDown() override
    {
        nfs::win32::shutdownUser32();
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        SDL_QuitSubSystem(SDL_INIT_EVENTS);
    }

    static SDL_Event fingerEvent(
        Uint32 type,
        SDL_TouchID touchId,
        SDL_FingerID fingerId,
        SDL_WindowID windowId,
        float dx = 0.0F,
        float dy = 0.0F)
    {
        SDL_Event event{};
        event.type = type;
        event.tfinger.touchID = touchId;
        event.tfinger.fingerID = fingerId;
        event.tfinger.windowID = windowId;
        event.tfinger.dx = dx;
        event.tfinger.dy = dy;
        return event;
    }

    static void processTouch(const SDL_Event& event, bool directDevice = true)
    {
        EXPECT_TRUE(nfs::win32::touch_detail::processTouchEvent(event, directDevice));
    }

    void pumpUserMessage(std::uint32_t message)
    {
        SDL_Event event{};
        event.type = SDL_EVENT_USER;
        event.user.data1 = reinterpret_cast<void*>(static_cast<std::uintptr_t>(message));
        ASSERT_TRUE(SDL_PushEvent(&event));

        nfs::abi::Msg msg{};
        ASSERT_EQ(GetMessageA_wrap(&msg, nullptr, 0, 0), 1);
        EXPECT_EQ(msg.message, message);
    }

    void sendFocusEvent(Uint32 type, SDL_WindowID windowId)
    {
        SDL_Event event{};
        event.type = type;
        event.window.windowID = windowId;
        ASSERT_TRUE(SDL_PushEvent(&event));
        pumpUserMessage(0x401U);
    }

    static bool waitForKeyEvent(Uint32 type)
    {
        const auto deadline = std::chrono::steady_clock::now() + 1000ms;
        for (;;)
        {
            SDL_PumpEvents();
            SDL_Event event{};
            if (SDL_PeepEvents(&event, 1, SDL_PEEKEVENT, type, type) > 0)
            {
                return true;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                return false;
            }
            std::this_thread::sleep_for(2ms);
        }
    }

    static bool hasQueuedKeyEvent()
    {
        SDL_PumpEvents();
        SDL_Event event{};
        return SDL_PeepEvents(
                   &event, 1, SDL_PEEKEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP) > 0;
    }
};

TEST_F(TouchInputTest, TapSchedulesSyntheticEnterWithFocus)
{
    sendFocusEvent(SDL_EVENT_WINDOW_FOCUS_GAINED, 42U);

    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 11U, 42U));
    const nfs::win32::TouchDelta pressed = nfs::win32::consumeTouchDelta();
    EXPECT_TRUE(pressed.active);
    EXPECT_FLOAT_EQ(pressed.deltaX, 0.0F);
    EXPECT_FLOAT_EQ(pressed.deltaY, 0.0F);

    processTouch(fingerEvent(SDL_EVENT_FINGER_UP, 7U, 11U, 42U));
    EXPECT_FALSE(nfs::win32::consumeTouchDelta().active);

    ASSERT_TRUE(waitForKeyEvent(SDL_EVENT_KEY_DOWN));
    nfs::abi::Msg message{};
    ASSERT_EQ(GetMessageA_wrap(&message, nullptr, 0, 0), 1);
    EXPECT_EQ(message.message, nfs::abi::WM_KEYDOWN);
    EXPECT_EQ(message.wParam, 0x0DU);

    message = {};
    ASSERT_EQ(GetMessageA_wrap(&message, nullptr, 0, 0), 1);
    EXPECT_EQ(message.message, nfs::abi::WM_CHAR);
    EXPECT_EQ(message.wParam, 0x0DU);

    ASSERT_TRUE(waitForKeyEvent(SDL_EVENT_KEY_UP));
    message = {};
    ASSERT_EQ(GetMessageA_wrap(&message, nullptr, 0, 0), 1);
    EXPECT_EQ(message.message, nfs::abi::WM_KEYUP);
    EXPECT_EQ(message.wParam, 0x0DU);
}

TEST_F(TouchInputTest, MotionAccumulatesAndSuppressesTap)
{
    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 11U, 42U));
    processTouch(fingerEvent(SDL_EVENT_FINGER_MOTION, 7U, 11U, 42U, 0.004F, 0.003F));
    nfs::win32::TouchDelta delta = nfs::win32::consumeTouchDelta();
    EXPECT_TRUE(delta.active);
    EXPECT_FLOAT_EQ(delta.deltaX, 0.004F);
    EXPECT_FLOAT_EQ(delta.deltaY, 0.003F);

    delta = nfs::win32::consumeTouchDelta();
    EXPECT_TRUE(delta.active);
    EXPECT_FLOAT_EQ(delta.deltaX, 0.0F);
    EXPECT_FLOAT_EQ(delta.deltaY, 0.0F);

    processTouch(fingerEvent(SDL_EVENT_FINGER_MOTION, 7U, 11U, 42U, 0.01F, 0.0F));
    nfs::win32::discardTouchDelta();
    delta = nfs::win32::consumeTouchDelta();
    EXPECT_TRUE(delta.active);
    EXPECT_FLOAT_EQ(delta.deltaX, 0.0F);
    EXPECT_FLOAT_EQ(delta.deltaY, 0.0F);

    processTouch(fingerEvent(SDL_EVENT_FINGER_UP, 7U, 11U, 42U));
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(hasQueuedKeyEvent());
    EXPECT_FALSE(nfs::win32::consumeTouchDelta().active);
}

TEST_F(TouchInputTest, IgnoresSecondaryFingerAndHandlesCancel)
{
    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 11U, 42U));
    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 12U, 42U));
    processTouch(fingerEvent(SDL_EVENT_FINGER_UP, 7U, 12U, 42U));
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(hasQueuedKeyEvent());
    EXPECT_TRUE(nfs::win32::consumeTouchDelta().active);

    processTouch(fingerEvent(SDL_EVENT_FINGER_MOTION, 7U, 11U, 42U, 0.05F, -0.02F));
    processTouch(fingerEvent(SDL_EVENT_FINGER_MOTION, 7U, 12U, 42U, 0.1F, 0.1F));
    nfs::win32::TouchDelta delta = nfs::win32::consumeTouchDelta();
    EXPECT_TRUE(delta.active);
    EXPECT_FLOAT_EQ(delta.deltaX, 0.05F);
    EXPECT_FLOAT_EQ(delta.deltaY, -0.02F);

    processTouch(fingerEvent(SDL_EVENT_FINGER_MOTION, 7U, 11U, 42U, 0.01F, 0.01F));
    delta = nfs::win32::consumeTouchDelta();
    EXPECT_TRUE(delta.active);
    EXPECT_FLOAT_EQ(delta.deltaX, 0.01F);
    EXPECT_FLOAT_EQ(delta.deltaY, 0.01F);

    processTouch(fingerEvent(SDL_EVENT_FINGER_CANCELED, 7U, 12U, 42U));
    EXPECT_TRUE(nfs::win32::consumeTouchDelta().active);

    processTouch(fingerEvent(SDL_EVENT_FINGER_CANCELED, 7U, 11U, 42U));
    EXPECT_FALSE(nfs::win32::consumeTouchDelta().active);
    processTouch(fingerEvent(SDL_EVENT_FINGER_UP, 7U, 11U, 42U));
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(hasQueuedKeyEvent());
}

TEST_F(TouchInputTest, FocusLossClearsTouchAndSuppressesTap)
{
    sendFocusEvent(SDL_EVENT_WINDOW_FOCUS_GAINED, 42U);
    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 11U, 42U));
    EXPECT_TRUE(nfs::win32::consumeTouchDelta().active);

    sendFocusEvent(SDL_EVENT_WINDOW_FOCUS_LOST, 42U);
    EXPECT_FALSE(nfs::win32::consumeTouchDelta().active);

    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 11U, 42U));
    processTouch(fingerEvent(SDL_EVENT_FINGER_UP, 7U, 11U, 42U));
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(hasQueuedKeyEvent());
}

TEST_F(TouchInputTest, RejectsIndirectTouchDevice)
{
    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 11U, 42U), false);
    EXPECT_FALSE(nfs::win32::consumeTouchDelta().active);

    processTouch(fingerEvent(SDL_EVENT_FINGER_DOWN, 7U, 11U, 42U));
    EXPECT_TRUE(nfs::win32::consumeTouchDelta().active);
}

TEST(ConfigTest, Defaults)
{
    std::vector<std::string> warnings;
    const nfs::app::Config config = nfs::app::parseConfig("", warnings);

    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(config.language, "auto");
    EXPECT_EQ(config.renderer, "auto");
    EXPECT_TRUE(config.startFullscreen);
    EXPECT_TRUE(config.vsync);
    EXPECT_TRUE(config.fullHd);
    EXPECT_EQ(config.displayMode, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(config.graphics.anisotropy, 16);
    EXPECT_FALSE(config.trackWindowFocus);
    EXPECT_EQ(config.network.port, 1030);
    EXPECT_EQ(config.joystick.axes[0][0], 0);
    EXPECT_EQ(config.joystick.axes[1][11], 0);
    EXPECT_EQ(config.joystick.escapeButton[0], -1);
}

TEST(ConfigTest, PartialFileKeepsTemplateDefaults)
{
    constexpr std::string_view text = R"(
[video]
display_mode = 0
)";

    std::vector<std::string> warnings;
    const nfs::app::Config config = nfs::app::parseConfig(text, warnings);

    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(config.renderer, "auto");
    EXPECT_TRUE(config.startFullscreen);
    EXPECT_TRUE(config.vsync);
    EXPECT_TRUE(config.fullHd);
    EXPECT_EQ(config.displayMode, nfs::app::DISPLAY_MODE_INTEGER_SCALING);
    EXPECT_FALSE(config.trackWindowFocus);
    EXPECT_EQ(config.network.port, 1030);
    EXPECT_EQ(config.joystick.axes[0][5], 5);
    EXPECT_EQ(config.joystick.axes[1][11], 0);
    EXPECT_EQ(config.joystick.dpadButtons[0][0], -1);
    EXPECT_EQ(config.joystick.escapeButton[0], -1);
    EXPECT_FALSE(config.joystick.applyDeadzone);
}

TEST(ConfigTest, BilinearDisplayModeParses)
{
    constexpr std::string_view text = R"(
[video]
display_mode = 1
)";

    std::vector<std::string> warnings;
    const nfs::app::Config config = nfs::app::parseConfig(text, warnings);

    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(config.displayMode, nfs::app::DISPLAY_MODE_BILINEAR_640X480);
}

TEST(ConfigTest, Overrides)
{
    constexpr std::string_view text = R"(
language = "german"

[video]
renderer = "gles2"
start_fullscreen = false
vsync = false
full_hd = false
display_mode = 3

[input]
track_window_focus = true
deadzone = true
disable_axes_in_menu = true

[input.joystick.0]
axes = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0]
dpad_buttons = [2, 3, 4, 5]
esc_button = 6
reset_button = 7

[network]
port = 4000

)";

    std::vector<std::string> warnings;
    const nfs::app::Config config = nfs::app::parseConfig(text, warnings);

    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(config.language, "german");
    EXPECT_EQ(config.renderer, "gles2");
    EXPECT_FALSE(config.startFullscreen);
    EXPECT_FALSE(config.vsync);
    EXPECT_FALSE(config.fullHd);
    EXPECT_EQ(config.displayMode, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_TRUE(config.trackWindowFocus);
    EXPECT_TRUE(config.joystick.applyDeadzone);
    EXPECT_TRUE(config.joystick.disableAxesInMenu);
    EXPECT_EQ(config.joystick.axes[0][11], 0);
    EXPECT_EQ(config.joystick.axes[0][1], 2);
    EXPECT_EQ(config.joystick.dpadButtons[0][3], 5);
    EXPECT_EQ(config.joystick.escapeButton[0], 6);
    EXPECT_EQ(config.joystick.resetButton[0], 7);
    EXPECT_EQ(config.network.port, 4000);
}

TEST(ConfigTest, InvalidValuesKeepDefaults)
{
    constexpr std::string_view text = R"(
language = "klingon"

[video]
renderer = "vulkan"
start_fullscreen = "yes"
vsync = "yes"
display_mode = 7
unknown_video_key = 1

[input.joystick.0]
axes = [1, 2]
esc_button = 100

[network]
port = 70000

)";

    std::vector<std::string> warnings;
    const nfs::app::Config config = nfs::app::parseConfig(text, warnings);

    EXPECT_FALSE(warnings.empty());
    EXPECT_EQ(config.language, "auto");
    EXPECT_EQ(config.renderer, "auto");
    EXPECT_TRUE(config.startFullscreen);
    EXPECT_TRUE(config.vsync);
    EXPECT_TRUE(config.fullHd);
    EXPECT_EQ(config.displayMode, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(config.joystick.axes[0][0], 0);
    EXPECT_EQ(config.joystick.axes[0][1], 1);
    EXPECT_EQ(config.joystick.escapeButton[0], -1);
    EXPECT_EQ(config.network.port, 1030);
}

TEST(ConfigTest, SerializedDefaultsRoundTrip)
{
    const nfs::app::Config defaults{};
    const std::string text = nfs::app::serializeConfig(defaults);

    std::vector<std::string> warnings;
    const nfs::app::Config config = nfs::app::parseConfig(text, warnings);

    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(config.language, defaults.language);
    EXPECT_EQ(config.renderer, defaults.renderer);
    EXPECT_EQ(config.startFullscreen, defaults.startFullscreen);
    EXPECT_EQ(config.vsync, defaults.vsync);
    EXPECT_EQ(config.fullHd, defaults.fullHd);
    EXPECT_EQ(config.displayMode, defaults.displayMode);
    EXPECT_EQ(config.trackWindowFocus, defaults.trackWindowFocus);
    EXPECT_TRUE(config.joystick.axes == defaults.joystick.axes);
    EXPECT_TRUE(config.joystick.dpadButtons == defaults.joystick.dpadButtons);
    EXPECT_TRUE(config.joystick.escapeButton == defaults.joystick.escapeButton);
    EXPECT_TRUE(config.joystick.resetButton == defaults.joystick.resetButton);
    EXPECT_EQ(config.network.port, defaults.network.port);
    EXPECT_EQ(nfs::app::serializeConfig(config), text);
}

TEST(ConfigTest, LoadConfigRewritesUnknownAndMissingKeys)
{
    const std::filesystem::path path = nfs::app::configPath();
    std::filesystem::create_directories(path.parent_path());
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "# custom comment\n"
                "config_version = 1\n"
                "language = 'french'\n"
                "\n"
                "[video]\n"
                "renderer = 'gles2'\n"
                "unknown_option = true\n"
                "\n"
                "[network]\n"
                "port = 4000\n";
    }

    nfs::app::loadConfig();

    const nfs::app::Config& config = nfs::app::config();
    EXPECT_EQ(config.language, "french");
    EXPECT_EQ(config.renderer, "gles2");
    EXPECT_EQ(config.displayMode, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(config.network.port, 4000);
    EXPECT_EQ(config.joystick.axes[0][5], 5);
    EXPECT_EQ(config.joystick.escapeButton[0], -1);

    std::ifstream file(path, std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
    EXPECT_EQ(text, nfs::app::serializeConfig(config));
    EXPECT_EQ(text.find("config_version"), std::string::npos);
    EXPECT_EQ(text.find("unknown_option"), std::string::npos);

    std::error_code error;
    std::filesystem::remove(path, error);
}

TEST(ConfigTest, LoadConfigMigratesLegacySquareDisplayModeToFullHd)
{
    const std::filesystem::path path = nfs::app::configPath();
    std::filesystem::create_directories(path.parent_path());
    {
        /* Legacy pre-Full-HD file (no full_hd key, old default display_mode = 2). */
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "[video]\n"
                "display_mode = 2\n"
                "renderer = 'auto'\n";
    }

    nfs::app::loadConfig();
    EXPECT_EQ(nfs::app::config().displayMode, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_TRUE(nfs::app::config().fullHd);

    /* Once migrated (full_hd key present), an explicit 4:3 choice must be respected. */
    nfs::app::Config explicitFourThree{};
    explicitFourThree.displayMode = nfs::app::DISPLAY_MODE_ASPECT_4_3;
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << nfs::app::serializeConfig(explicitFourThree);
    }
    nfs::app::loadConfig();
    EXPECT_EQ(nfs::app::config().displayMode, nfs::app::DISPLAY_MODE_ASPECT_4_3);

    std::error_code error;
    std::filesystem::remove(path, error);
}

TEST(ConfigTest, LoadConfigLeavesCompleteSchemaUntouched)
{
    const std::filesystem::path path = nfs::app::configPath();
    std::filesystem::create_directories(path.parent_path());

    std::string text = "# keep this comment\n" + nfs::app::serializeConfig(nfs::app::Config{});
    constexpr std::string_view RENDERER = "renderer = 'auto'";
    const std::size_t position = text.find(RENDERER);
    ASSERT_NE(position, std::string::npos);
    text.replace(position, RENDERER.size(), "renderer = 'vulkan'");
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << text;
    }

    nfs::app::loadConfig();

    EXPECT_EQ(nfs::app::config().renderer, "auto");
    std::ifstream file(path, std::ios::binary);
    const std::string actual(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
    EXPECT_EQ(actual, text);

    std::error_code error;
    std::filesystem::remove(path, error);
}

TEST(ConfigTest, ToggleWidescreenPersistsDisplayMode)
{
    const std::filesystem::path path = nfs::app::configPath();
    std::filesystem::create_directories(path.parent_path());

    nfs::app::Config original{};
    original.vsync = false;
    original.network.port = 4000;
    original.joystick.axes[0][5] = 9;
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << nfs::app::serializeConfig(original);
    }

    /* Default is Full HD widescreen (3), so first toggle switches to 4:3 (2). */
    EXPECT_EQ(nfs::app::toggleWidescreenDisplayMode(), nfs::app::DISPLAY_MODE_ASPECT_4_3);

    {
        std::ifstream file(path, std::ios::binary);
        const std::string text(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
        std::vector<std::string> warnings;
        const nfs::app::Config saved = nfs::app::parseConfig(text, warnings);
        EXPECT_TRUE(warnings.empty());
        EXPECT_EQ(saved.displayMode, nfs::app::DISPLAY_MODE_ASPECT_4_3);
        EXPECT_EQ(saved.vsync, original.vsync);
        EXPECT_EQ(saved.network.port, original.network.port);
        EXPECT_EQ(saved.joystick.axes[0][5], original.joystick.axes[0][5]);
    }

    EXPECT_EQ(nfs::app::toggleWidescreenDisplayMode(), nfs::app::DISPLAY_MODE_WIDESCREEN);

    {
        std::ifstream file(path, std::ios::binary);
        const std::string text(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
        std::vector<std::string> warnings;
        const nfs::app::Config saved = nfs::app::parseConfig(text, warnings);
        EXPECT_TRUE(warnings.empty());
        EXPECT_EQ(saved.displayMode, nfs::app::DISPLAY_MODE_WIDESCREEN);
    }

    std::error_code error;
    std::filesystem::remove(path, error);
}

TEST(ConfigTest, ToggleWidescreenCreatesConfigWhenMissing)
{
    const std::filesystem::path path = nfs::app::configPath();
    std::error_code error;
    std::filesystem::remove(path, error);

    /* Missing config starts from default (widescreen = 3), so toggle writes 4:3 (2). */
    EXPECT_EQ(nfs::app::toggleWidescreenDisplayMode(), nfs::app::DISPLAY_MODE_ASPECT_4_3);
    ASSERT_TRUE(std::filesystem::is_regular_file(path, error));

    std::ifstream file(path, std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
    std::vector<std::string> warnings;
    const nfs::app::Config saved = nfs::app::parseConfig(text, warnings);
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(saved.displayMode, nfs::app::DISPLAY_MODE_ASPECT_4_3);

    std::filesystem::remove(path, error);
}

TEST(ConfigTest, ToggleWidescreenKeepsInvalidConfig)
{
    const std::filesystem::path path = nfs::app::configPath();
    std::filesystem::create_directories(path.parent_path());
    constexpr std::string_view INVALID = "[video\nrenderer =";
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << INVALID;
    }

    EXPECT_EQ(nfs::app::toggleWidescreenDisplayMode(), -1);

    std::ifstream file(path, std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
    EXPECT_EQ(text, std::string(INVALID));

    std::error_code error;
    std::filesystem::remove(path, error);
}

TEST(ConfigTest, LanguageNamesMapToGameIndices)
{
    EXPECT_EQ(nfs::app::languageIndexFromName("english"), 0);
    EXPECT_EQ(nfs::app::languageIndexFromName("german"), 1);
    EXPECT_EQ(nfs::app::languageIndexFromName("french"), 2);
    EXPECT_EQ(nfs::app::languageIndexFromName("spanish"), 3);
    EXPECT_EQ(nfs::app::languageIndexFromName("italian"), 4);
    EXPECT_EQ(nfs::app::languageIndexFromName("swedish"), 5);
    EXPECT_EQ(nfs::app::languageIndexFromName("polish"), -1);
    EXPECT_EQ(nfs::app::languageIndexFromLocale("en_US"), 0);
    EXPECT_EQ(nfs::app::languageIndexFromLocale("de_DE"), 1);
    EXPECT_EQ(nfs::app::languageIndexFromLocale("fr-FR"), 2);
    EXPECT_EQ(nfs::app::languageIndexFromLocale("es"), 3);
    EXPECT_EQ(nfs::app::languageIndexFromLocale("it_IT"), 4);
    EXPECT_EQ(nfs::app::languageIndexFromLocale("sv_SE"), 5);
    EXPECT_EQ(nfs::app::languageIndexFromLocale("pl_PL"), -1);
    EXPECT_EQ(nfs::app::resolveLanguageIndex("swedish"), 5);
    EXPECT_EQ(nfs::app::resolveLanguageIndex("unknown"), 0);
}

TEST(DisplayRectTest, AspectFitAlwaysPreservesFourByThree)
{
    nfs::glide::DisplayRect rect = nfs::glide::fitDisplayRect(640, 480, false);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 640);
    EXPECT_EQ(rect.height, 480);

    rect = nfs::glide::fitDisplayRect(800, 600, false);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 800);
    EXPECT_EQ(rect.height, 600);

    rect = nfs::glide::fitDisplayRect(1000, 800, false);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 25);
    EXPECT_EQ(rect.width, 1000);
    EXPECT_EQ(rect.height, 750);

    rect = nfs::glide::fitDisplayRect(1000, 700, false);
    EXPECT_EQ(rect.x, 33);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 933);
    EXPECT_EQ(rect.height, 700);
}

TEST(DisplayRectTest, IntegerScalingUsesLargestWholeFactor)
{
    nfs::glide::DisplayRect rect = nfs::glide::fitDisplayRect(640, 480, true);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 640);
    EXPECT_EQ(rect.height, 480);

    rect = nfs::glide::fitDisplayRect(1280, 960, true);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 1280);
    EXPECT_EQ(rect.height, 960);

    rect = nfs::glide::fitDisplayRect(1920, 1080, true);
    EXPECT_EQ(rect.x, 320);
    EXPECT_EQ(rect.y, 60);
    EXPECT_EQ(rect.width, 1280);
    EXPECT_EQ(rect.height, 960);

    rect = nfs::glide::fitDisplayRect(1000, 800, true);
    EXPECT_EQ(rect.x, 180);
    EXPECT_EQ(rect.y, 160);
    EXPECT_EQ(rect.width, 640);
    EXPECT_EQ(rect.height, 480);
}

TEST(DisplayRectTest, DisplayModeSelectsPresentationRect)
{
    nfs::glide::DisplayRect rect =
        nfs::glide::displayRectForMode(1920, 1080, nfs::app::DISPLAY_MODE_INTEGER_SCALING);
    EXPECT_EQ(rect.x, 320);
    EXPECT_EQ(rect.y, 60);
    EXPECT_EQ(rect.width, 1280);
    EXPECT_EQ(rect.height, 960);

    rect = nfs::glide::displayRectForMode(1280, 720, nfs::app::DISPLAY_MODE_BILINEAR_640X480);
    EXPECT_EQ(rect.x, 160);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 960);
    EXPECT_EQ(rect.height, 720);

    rect = nfs::glide::displayRectForMode(1280, 720, nfs::app::DISPLAY_MODE_ASPECT_4_3);
    EXPECT_EQ(rect.x, 160);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 960);
    EXPECT_EQ(rect.height, 720);

    rect = nfs::glide::displayRectForMode(1280, 720, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 1280);
    EXPECT_EQ(rect.height, 720);

    rect = nfs::glide::displayRectForMode(1920, 1080, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 1920);
    EXPECT_EQ(rect.height, 1080);

    rect = nfs::glide::displayRectForMode(2560, 1080, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 2560);
    EXPECT_EQ(rect.height, 1080);

    rect = nfs::glide::displayRectForMode(3840, 1080, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(rect.x, 624);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 2592);
    EXPECT_EQ(rect.height, 1080);

    rect = nfs::glide::displayRectForMode(1280, 960, nfs::app::DISPLAY_MODE_WIDESCREEN);
    EXPECT_EQ(rect.x, 0);
    EXPECT_EQ(rect.y, 0);
    EXPECT_EQ(rect.width, 1280);
    EXPECT_EQ(rect.height, 960);
}

TEST(DisplayMappingTest, MapsWindowCoordinatesThroughLetterbox)
{
    using namespace nfs::win32::dinput_detail;

    const WindowDisplayMapping mapping = windowDisplayMapping(
        1000, 800, 1000, 800, nfs::app::DISPLAY_MODE_ASPECT_4_3);
    EXPECT_FLOAT_EQ(mapping.left, 0.0F);
    EXPECT_FLOAT_EQ(mapping.top, 25.0F);
    EXPECT_FLOAT_EQ(mapping.width, 1000.0F);
    EXPECT_FLOAT_EQ(mapping.height, 750.0F);
    EXPECT_FLOAT_EQ(windowToGameX(mapping, 500.0F), 320.0F);
    EXPECT_FLOAT_EQ(windowToGameY(mapping, 400.0F), 240.0F);
    EXPECT_FLOAT_EQ(gameToWindowX(mapping, 320.0F), 500.0F);
    EXPECT_FLOAT_EQ(gameToWindowY(mapping, 240.0F), 400.0F);
    EXPECT_FLOAT_EQ(normalizedDeltaToGameX(mapping, 0.1F), 64.0F);
    EXPECT_FLOAT_EQ(normalizedDeltaToGameY(mapping, 0.1F), 51.2F);
}

TEST(DisplayMappingTest, ConvertsHiDpiPixelsToWindowCoordinates)
{
    using namespace nfs::win32::dinput_detail;

    const WindowDisplayMapping mapping = windowDisplayMapping(
        800, 600, 1200, 900, nfs::app::DISPLAY_MODE_INTEGER_SCALING);
    EXPECT_FLOAT_EQ(mapping.left, 560.0F / 3.0F);
    EXPECT_FLOAT_EQ(mapping.top, 140.0F);
    EXPECT_FLOAT_EQ(mapping.width, 1280.0F / 3.0F);
    EXPECT_FLOAT_EQ(mapping.height, 320.0F);
    EXPECT_FLOAT_EQ(windowToGameX(mapping, 400.0F), 320.0F);
    EXPECT_FLOAT_EQ(windowToGameY(mapping, 300.0F), 240.0F);
    EXPECT_FLOAT_EQ(gameToWindowX(mapping, 320.0F), 400.0F);
    EXPECT_FLOAT_EQ(gameToWindowY(mapping, 240.0F), 300.0F);
}

TEST(ConfigTest, ParseErrorThrows)
{
    std::vector<std::string> warnings;
    try
    {
        (void)nfs::app::parseConfig("[video\nrenderer =", warnings);
        FAIL() << "expected std::runtime_error";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_NE(std::string_view(error.what()).find("TOML parse error"), std::string_view::npos);
    }
}

TEST(ConfigTest, GraphicsConfigOverridesAndValidation)
{
    std::vector<std::string> warnings;
    const std::string text =
        "[graphics]\n"
        "render_mode = \"remaster\"\n"
        "render_scale = 1.5\n"
        "msaa = 8\n"
        "per_pixel_lighting = false\n"
        "ssao = false\n"
        "ssao_intensity = 0.70\n"
        "ssr = true\n"
        "ssr_intensity = 0.60\n"
        "fxaa = false\n"
        "bloom = true\n"
        "bloom_intensity = 0.65\n"
        "sharpen = false\n"
        "sharpen_intensity = 0.55\n"
        "motion_blur = true\n"
        "motion_blur_intensity = 0.75\n"
        "exposure = 1.25\n"
        "tone_mapping = \"reinhard\"\n"
        "anisotropy = 8\n"
        "hd_textures = false\n"
        "dump_textures = true\n";
    const nfs::app::Config parsed = nfs::app::parseConfig(text, warnings);
    EXPECT_TRUE(warnings.empty());
    EXPECT_EQ(parsed.graphics.renderMode, "remaster");
    EXPECT_NEAR(parsed.graphics.renderScale, 1.5F, 0.001F);
    EXPECT_EQ(parsed.graphics.msaa, 8);
    EXPECT_FALSE(parsed.graphics.perPixelLighting);
    EXPECT_FALSE(parsed.graphics.ssao);
    EXPECT_NEAR(parsed.graphics.ssaoIntensity, 0.70F, 0.001F);
    EXPECT_TRUE(parsed.graphics.ssr);
    EXPECT_NEAR(parsed.graphics.ssrIntensity, 0.60F, 0.001F);
    EXPECT_FALSE(parsed.graphics.fxaa);
    EXPECT_TRUE(parsed.graphics.bloom);
    EXPECT_NEAR(parsed.graphics.bloomIntensity, 0.65F, 0.001F);
    EXPECT_FALSE(parsed.graphics.sharpen);
    EXPECT_NEAR(parsed.graphics.sharpenIntensity, 0.55F, 0.001F);
    EXPECT_TRUE(parsed.graphics.motionBlur);
    EXPECT_NEAR(parsed.graphics.motionBlurIntensity, 0.75F, 0.001F);
    EXPECT_NEAR(parsed.graphics.exposure, 1.25F, 0.001F);
    EXPECT_EQ(parsed.graphics.toneMapping, "reinhard");
    EXPECT_EQ(parsed.graphics.anisotropy, 8);
    EXPECT_FALSE(parsed.graphics.hdTextures);
    EXPECT_TRUE(parsed.graphics.dumpTextures);

    std::vector<std::string> invalidWarnings;
    const std::string invalidText =
        "[graphics]\n"
        "render_mode = \"bogus\"\n"
        "render_scale = 5.0\n"
        "msaa = 3\n"
        "exposure = 9.0\n"
        "tone_mapping = \"invalid\"\n"
        "anisotropy = 3\n";
    const nfs::app::Config fallback = nfs::app::parseConfig(invalidText, invalidWarnings);
    EXPECT_EQ(invalidWarnings.size(), 6u);
    EXPECT_EQ(fallback.graphics.renderMode, "enhanced");
    EXPECT_NEAR(fallback.graphics.renderScale, 1.0F, 0.001F);
    EXPECT_EQ(fallback.graphics.msaa, 4);
    EXPECT_NEAR(fallback.graphics.exposure, 0.95F, 0.001F);
    EXPECT_EQ(fallback.graphics.toneMapping, "aces");
    EXPECT_EQ(fallback.graphics.anisotropy, 16);
}

TEST(TexturePackTest, DumpAndLoadReplacementRoundTrip)
{
    TemporaryDirectory dir;
    ASSERT_TRUE(dir.create());

    nfs::game::TexturePackManager manager;
    manager.setRootDirectory(dir.path() / "textures");

    const std::uint8_t pixels[16] = {
        255, 0, 0, 255,
        0, 255, 0, 255,
        0, 0, 255, 255,
        255, 255, 255, 128,
    };
    const std::uint64_t hash = nfs::game::hashTextureRgba(2, 2, pixels, sizeof(pixels));
    EXPECT_EQ(nfs::game::formatTextureHash(hash).size(), 16u);
    EXPECT_EQ(manager.findReplacement(hash), nullptr);

    ASSERT_TRUE(manager.dumpTexture(hash, 2, 2, pixels));
    const std::filesystem::path dumpedFile = dir.path() / "textures" / "dump" / (nfs::game::formatTextureHash(hash) + ".png");
    ASSERT_TRUE(std::filesystem::is_regular_file(dumpedFile));

    const std::filesystem::path replacementFile = dir.path() / "textures" / (nfs::game::formatTextureHash(hash) + ".png");
    std::filesystem::copy_file(dumpedFile, replacementFile);
    manager.clearCache();

    const nfs::game::HdTextureImage* loaded = manager.findReplacement(hash);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->width, 2u);
    EXPECT_EQ(loaded->height, 2u);
    ASSERT_EQ(loaded->rgba.size(), sizeof(pixels));
    EXPECT_EQ(std::memcmp(loaded->rgba.data(), pixels, sizeof(pixels)), 0);

    dir.cleanup();
}

TEST(RemasterSceneBridgeTest, CapturesTelemetryCameraAndRaceLifecycle)
{
    nfs::remaster::SceneBridge bridge;
    bridge.onRaceTelemetry(3, 1, 65536 * 40, 5200, 8000, 64, 4, 2, false);
    const std::int32_t identityFixed[9] = {
        65536, 0, 0,
        0, 65536, 0,
        0, 0, 65536,
    };
    bridge.onCameraOrientationFixed16(identityFixed);
    bridge.onFogState(true, 0.02F, 0.02F, 0.04F);
    bridge.onFrameSwap();

    const nfs::remaster::SceneFrame raceFrame = bridge.snapshot();
    EXPECT_TRUE(raceFrame.inRace);
    EXPECT_EQ(raceFrame.frameIndex, 1u);
    ASSERT_EQ(raceFrame.cars.size(), 1u);
    EXPECT_EQ(raceFrame.cars[0].carIndex, 3);
    EXPECT_NEAR(raceFrame.cars[0].speedMetersPerSec, 40.0F, 0.01F);
    EXPECT_TRUE(raceFrame.camera.orientationValid);
    EXPECT_TRUE(raceFrame.environment.nightMode);

    /* Next frame without race telemetry transitions back to menu state. */
    bridge.onFrameSwap();
    EXPECT_FALSE(bridge.snapshot().inRace);
}

TEST(RemasterLoadersTest, ParsesSyntheticGeoCarAndGeneratesNormalsTangents)
{
    std::vector<std::uint8_t> geo(128 + 52 + 4 * 6 + 12, 0);
    /* Part 0: 4 vertices, 1 quad polygon. */
    geo[128 + 0] = 4;
    geo[128 + 4] = 1;

    const std::size_t vtxOff = 128 + 52;
    auto writeI16 = [&](std::size_t off, std::int16_t v) {
        const auto u = static_cast<std::uint16_t>(v);
        geo[off + 0] = static_cast<std::uint8_t>(u & 0xFFu);
        geo[off + 1] = static_cast<std::uint8_t>((u >> 8) & 0xFFu);
    };
    writeI16(vtxOff + 0, -256); writeI16(vtxOff + 2, 0); writeI16(vtxOff + 4, -256);
    writeI16(vtxOff + 6, +256); writeI16(vtxOff + 8, 0); writeI16(vtxOff + 10, -256);
    writeI16(vtxOff + 12, +256); writeI16(vtxOff + 14, 0); writeI16(vtxOff + 16, +256);
    writeI16(vtxOff + 18, -256); writeI16(vtxOff + 20, 0); writeI16(vtxOff + 22, +256);

    const std::size_t polyOff = vtxOff + 24;
    geo[polyOff + 4] = 0;
    geo[polyOff + 5] = 1;
    geo[polyOff + 6] = 2;
    geo[polyOff + 7] = 3;
    geo[polyOff + 8] = 'b';
    geo[polyOff + 9] = 'o';
    geo[polyOff + 10] = 'd';
    geo[polyOff + 11] = 'y';

    std::string error;
    const auto parsed = nfs::remaster::parseGeoCarBuffer(geo, "test_car", error);
    ASSERT_TRUE(parsed.has_value()) << error;
    ASSERT_EQ(parsed->subMeshes.size(), 1u);
    EXPECT_EQ(parsed->subMeshes[0].indices.size(), 6u);
    EXPECT_EQ(parsed->subMeshes[0].material.tag, nfs::remaster::MaterialTag::CarPaint);
    EXPECT_TRUE(parsed->bounds.valid);
    for (const auto& v : parsed->subMeshes[0].vertices)
    {
        EXPECT_NEAR(nfs::remaster::length(v.normal), 1.0F, 0.01F);
    }

    const nfs::remaster::MeshAsset fallbackCar = nfs::remaster::buildFallbackSportsCarMesh();
    EXPECT_GE(fallbackCar.subMeshes.size(), 8u);
    EXPECT_TRUE(fallbackCar.bounds.valid);
}

TEST(RemasterLoadersTest, ParsesSyntheticTrkAndBuildsFallbackCircuit)
{
    std::vector<std::uint8_t> trk(16 + 4 * 16, 0);
    trk[0] = 'T';
    trk[1] = 'R';
    trk[2] = 'K';
    trk[4] = 4; /* 4 spline nodes */
    trk[8] = 1; /* closed loop */

    auto writeI32 = [&](std::size_t off, std::int32_t v) {
        const auto u = static_cast<std::uint32_t>(v);
        trk[off + 0] = static_cast<std::uint8_t>(u & 0xFFu);
        trk[off + 1] = static_cast<std::uint8_t>((u >> 8) & 0xFFu);
        trk[off + 2] = static_cast<std::uint8_t>((u >> 16) & 0xFFu);
        trk[off + 3] = static_cast<std::uint8_t>((u >> 24) & 0xFFu);
    };
    const std::int32_t coords[4][3] = {
        {0, 0, 0},
        {0, 0, 20 * 65536},
        {20 * 65536, 0, 20 * 65536},
        {20 * 65536, 0, 0},
    };
    for (std::size_t i = 0; i < 4; ++i)
    {
        const std::size_t off = 16 + i * 16;
        writeI32(off + 0, coords[i][0]);
        writeI32(off + 4, coords[i][1]);
        writeI32(off + 8, coords[i][2]);
        writeI32(off + 12, 6 * 65536);
    }

    std::string error;
    const auto parsed = nfs::remaster::parseTrkBuffer(trk, "test_track", error);
    ASSERT_TRUE(parsed.has_value()) << error;
    ASSERT_EQ(parsed->subMeshes.size(), 2u);
    EXPECT_EQ(parsed->subMeshes[0].material.tag, nfs::remaster::MaterialTag::Asphalt);
    EXPECT_EQ(parsed->subMeshes[1].material.tag, nfs::remaster::MaterialTag::Terrain);
    EXPECT_GT(parsed->subMeshes[0].indices.size(), 0u);

    const nfs::remaster::MeshAsset circuit = nfs::remaster::buildFallbackTrackMesh();
    EXPECT_EQ(circuit.subMeshes.size(), 2u);
    EXPECT_TRUE(circuit.bounds.valid);
}

TEST(RemasterGltfTest, ParsesMinimalGltfAndResolvesFallback)
{
    /* Minimal self-contained glTF 2.0 JSON with a single triangle (base64 data URI). */
    const std::string gltfJson =
        "{"
        "\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":36,\"uri\":\"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]}],"
        "\"materials\":[{\"name\":\"CarPaint_Red\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.9,0.1,0.1,1.0],\"metallicFactor\":0.8,\"roughnessFactor\":0.2}}],"
        "\"meshes\":[{\"name\":\"Chassis\",\"primitives\":[{\"attributes\":{\"POSITION\":0},\"material\":0}]}]"
        "}";

    std::vector<std::uint8_t> bytes(gltfJson.begin(), gltfJson.end());
    std::string error;
    const auto parsed = nfs::remaster::parseGltfBuffer(bytes, "mini_car", error);
    ASSERT_TRUE(parsed.has_value()) << error;
    ASSERT_EQ(parsed->subMeshes.size(), 1u);
    EXPECT_EQ(parsed->subMeshes[0].vertices.size(), 3u);
    EXPECT_NEAR(parsed->subMeshes[0].material.metallic, 0.8F, 0.01F);
    EXPECT_NEAR(parsed->subMeshes[0].material.roughness, 0.2F, 0.01F);

    /* Fallback chain returns procedural sports car when neither .glb nor .geo exists. */
    TemporaryDirectory emptyDir;
    ASSERT_TRUE(emptyDir.create());
    const nfs::remaster::MeshAsset fallback = nfs::remaster::loadCarAssetWithFallback(
        "mclaren",
        emptyDir.path() / "assets",
        emptyDir.path() / "gamedata");
    EXPECT_EQ(fallback.id, "mclaren");
    EXPECT_GE(fallback.subMeshes.size(), 8u);
    emptyDir.cleanup();
}

TEST(RemasterPbrHelpersTest, WheelMatrixAndCarPaintAndTrackFallback)
{
    const nfs::remaster::Vec4 red = nfs::remaster::carPaintColorForIndex(0);
    const nfs::remaster::Vec4 silver = nfs::remaster::carPaintColorForIndex(1);
    const nfs::remaster::Vec4 wrapped = nfs::remaster::carPaintColorForIndex(8);
    EXPECT_GT(red.x, 0.7F);
    EXPECT_NEAR(silver.x, silver.y, 0.05F);
    EXPECT_NEAR(wrapped.x, red.x, 0.001F);

    const nfs::remaster::Mat4 frontWheel = nfs::remaster::buildWheelLocalMatrix({1.0F, 0.34F, 1.35F}, 0.25F, 1.2F, true);
    const nfs::remaster::Mat4 rearWheel = nfs::remaster::buildWheelLocalMatrix({1.0F, 0.34F, -1.35F}, 0.25F, 1.2F, false);
    /* Front wheel matrix includes yaw (m[2] != 0), rear wheel does not. */
    EXPECT_GT(std::fabs(frontWheel.m[2]), 0.01F);
    EXPECT_NEAR(rearWheel.m[2], 0.0F, 0.0001F);

    TemporaryDirectory emptyDir;
    ASSERT_TRUE(emptyDir.create());
    const nfs::remaster::MeshAsset track = nfs::remaster::loadTrackAssetWithFallback(
        "proving_grounds",
        emptyDir.path() / "assets",
        emptyDir.path() / "gamedata");
    EXPECT_EQ(track.id, "proving_grounds");
    EXPECT_EQ(track.subMeshes.size(), 2u);
    emptyDir.cleanup();
}

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);

    TemporaryDirectory home;
    if (!home.create())
    {
        std::fprintf(stderr, "FAIL: cannot create temporary test directory\n");
        return 1;
    }

#ifdef _WIN32
    _putenv_s("APPDATA", home.path().string().c_str());
#else
    setenv("HOME", home.path().string().c_str(), 1);
#endif

    std::error_code error;
    const std::filesystem::path previousDirectory = std::filesystem::current_path();
    std::filesystem::current_path(home.path(), error);
    if (error)
    {
        std::fprintf(stderr, "FAIL: cannot enter temporary test directory\n");
        return 1;
    }

    nfs::win32::initializePaths();

    const int result = RUN_ALL_TESTS();

    std::filesystem::current_path(previousDirectory, error);
    nfs::abi::HandleTable::releaseAll();
    home.cleanup();
    return result;
}
