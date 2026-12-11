/*
 * Scorbit SDK
 *
 * (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
 *
 * MIT License
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 */

#include <utils/app_bundle.h>
#include <scorbit_sdk/self_update.h>

#include <catch2/catch_test_macros.hpp>
#include <boost/filesystem.hpp>
#include <boost/predef.h>
#include <fstream>
#include <iterator>

using namespace scorbit::detail;
namespace fs = boost::filesystem;

namespace {

struct TempDir {
    fs::path path {fs::temp_directory_path() / fs::unique_path("test_app_bundle_%%%%-%%%%")};
    TempDir() { fs::create_directories(path); }
    ~TempDir()
    {
        boost::system::error_code ec;
        fs::remove_all(path, ec);
    }
};

// A bundle with its binary saying @p what
fs::path makeBundle(const fs::path &bundle, const std::string &what)
{
    fs::create_directories(bundle / "Contents" / "MacOS");
    std::ofstream(fs::path {bundle / "Contents" / "MacOS" / "scorbitd"}.string()) << what;
    std::ofstream(fs::path {bundle / "Contents" / "Info.plist"}.string()) << what;
    return bundle / "Contents" / "MacOS" / "scorbitd";
}

std::string read(const fs::path &path)
{
    std::ifstream ifs(path.string());
    return {std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("A program runs from a bundle only at <name>.app/Contents/MacOS")
{
    CHECK(enclosingAppBundle("/x/Scorbit Helper.app/Contents/MacOS/scorbitd")
          == fs::path {"/x/Scorbit Helper.app"});
    CHECK_FALSE(enclosingAppBundle("/usr/local/bin/scorbitd"));
    CHECK_FALSE(enclosingAppBundle("/x/A.app/Contents/Resources/scorbitd"));
    CHECK_FALSE(enclosingAppBundle("/x/A.bundle/Contents/MacOS/scorbitd"));
    CHECK_FALSE(enclosingAppBundle("/x/.app/Contents/MacOS/scorbitd"));

    CHECK(selfUpdateDir("/x/A.app") == fs::path {"/x/.scorbit-selfupdate"});
}

TEST_CASE("A library inside a bundle's Contents is recognised")
{
    CHECK(isInsideAppBundle("/x/A.app/Contents/Frameworks/libscorbit_sdk.dylib"));
    CHECK(isInsideAppBundle("/x/A.app/Contents/MacOS/scorbitd"));
    CHECK_FALSE(isInsideAppBundle("/usr/local/lib/libscorbit_sdk.dylib"));
    CHECK_FALSE(isInsideAppBundle("/x/A.app/libscorbit_sdk.dylib"));
}

#if !BOOST_OS_WINDOWS
TEST_CASE("The self-update lock reports an update only while a live owner holds it")
{
    TempDir tmp;
    const auto binary = makeBundle(tmp.path / "A.app", "old");
    const auto dir = selfUpdateDir(tmp.path / "A.app");

    CHECK_FALSE(scorbit::selfUpdateInProgress(binary.string())); // no directory

    std::string error;
    {
        auto lock = SelfUpdateLock::acquire(dir, error);
        REQUIRE(lock);
        CHECK(scorbit::selfUpdateInProgress(binary.string()));

        // A second owner is refused while the first lives
        std::string second;
        CHECK_FALSE(SelfUpdateLock::acquire(dir, second));
        CHECK(second.find("another live process") != std::string::npos);

        // Not stale while held
        removeStaleSelfUpdateDir(tmp.path / "A.app");
        CHECK(fs::exists(dir));
    }

    // Released, as when the owner dies: the directory stays, but no update is under way
    CHECK(fs::exists(dir));
    CHECK_FALSE(scorbit::selfUpdateInProgress(binary.string()));

    removeStaleSelfUpdateDir(tmp.path / "A.app");
    CHECK_FALSE(fs::exists(dir));
}

TEST_CASE("A kept self-update directory is never removed, and reports updates blocked")
{
    TempDir tmp;
    const auto binary = makeBundle(tmp.path / "A.app", "new");
    const auto dir = selfUpdateDir(tmp.path / "A.app");
    fs::create_directories(dir / "new" / "A.app");
    CHECK_FALSE(scorbit::selfUpdateBlocked(binary.string()));

    REQUIRE(markSelfUpdateDirKept(tmp.path / "A.app", "anchor apple generic"));
    CHECK(isSelfUpdateDirKept(tmp.path / "A.app"));
    CHECK(keptRequirement(tmp.path / "A.app") == "anchor apple generic");
    CHECK(scorbit::selfUpdateBlocked(binary.string()));
    // No live owner: not in progress, but blocked
    CHECK_FALSE(scorbit::selfUpdateInProgress(binary.string()));

    removeStaleSelfUpdateDir(tmp.path / "A.app");
    CHECK(fs::exists(dir / "new" / "A.app"));
    CHECK(scorbit::selfUpdateBlocked(binary.string()));

    // Once the original is moved back by hand and the directory removed
    fs::remove_all(dir);
    CHECK_FALSE(scorbit::selfUpdateBlocked(binary.string()));
}

TEST_CASE("A self-update directory without a lock file is stale")
{
    TempDir tmp;
    const auto binary = makeBundle(tmp.path / "A.app", "old");
    const auto dir = selfUpdateDir(tmp.path / "A.app");
    fs::create_directories(dir / "new");

    CHECK_FALSE(scorbit::selfUpdateInProgress(binary.string()));
    removeStaleSelfUpdateDir(tmp.path / "A.app");
    CHECK_FALSE(fs::exists(dir));
}
#endif

TEST_CASE("The probe is false for anything but a program in a bundle")
{
    CHECK_FALSE(scorbit::selfUpdateInProgress("/usr/local/bin/scorbitd"));
    CHECK_FALSE(scorbit::selfUpdateInProgress(""));
    CHECK_FALSE(sb_self_update_in_progress(nullptr));
    CHECK_FALSE(scorbit::selfUpdateBlocked("/usr/local/bin/scorbitd"));
    CHECK_FALSE(sb_self_update_blocked(nullptr));
    CHECK(scorbit::selfUpdateRefusal("/usr/local/bin/scorbitd")
          == scorbit::SelfUpdateRefusal::NotRefused);
    CHECK(sb_self_update_refusal(nullptr) == SB_SELF_UPDATE_NOT_REFUSED);
}

#if BOOST_OS_MACOS
TEST_CASE("A bundle swap exchanges the bundles, or leaves the original")
{
    TempDir tmp;
    const auto target = tmp.path / "A.app";
    const auto candidate = tmp.path / "staging" / "A.app";
    makeBundle(target, "old");
    makeBundle(candidate, "new");
    const auto binary = target / "Contents" / "MacOS" / "scorbitd";

    std::vector<fs::path> checked;
    std::string error;

    SECTION("both checks pass: swapped, the old bundle left at the candidate's path")
    {
        const BundleCheck pass = [&](const fs::path &b, std::string &) {
            checked.push_back(b);
            return true;
        };
        REQUIRE(swapAppBundle(target, candidate, pass, error) == SwapResult::Swapped);
        CHECK(read(binary) == "new");
        CHECK(read(candidate / "Contents" / "MacOS" / "scorbitd") == "old");
        CHECK(checked == std::vector<fs::path> {candidate, target});
    }

    SECTION("the new bundle fails its check: nothing is touched")
    {
        const BundleCheck failNew = [&](const fs::path &, std::string &e) {
            e = "bad signature";
            return false;
        };
        CHECK(swapAppBundle(target, candidate, failNew, error) == SwapResult::NotSwapped);
        CHECK(error == "bad signature");
        CHECK(read(binary) == "old");
    }

    SECTION("the swapped-in bundle fails its check: the original is swapped back")
    {
        int calls = 0;
        const BundleCheck failAfter = [&](const fs::path &, std::string &e) {
            if (++calls == 2) {
                e = "changed on disk";
                return false;
            }
            return true;
        };
        CHECK(swapAppBundle(target, candidate, failAfter, error) == SwapResult::NotSwapped);
        CHECK(error.find("changed on disk") != std::string::npos);
        CHECK(read(binary) == "old");
        CHECK(read(candidate / "Contents" / "MacOS" / "scorbitd") == "new");
    }

    SECTION("a missing target is never created")
    {
        fs::remove_all(target);
        const BundleCheck pass = [](const fs::path &, std::string &) { return true; };
        CHECK(swapAppBundle(target, candidate, pass, error) == SwapResult::NotSwapped);
        CHECK_FALSE(fs::exists(target));
    }

    SECTION("the step before the swap runs after the candidate's check, and can stop it")
    {
        int before = 0;
        const BundleCheck failNew = [](const fs::path &, std::string &) { return false; };
        const BundleCheck pass = [](const fs::path &, std::string &) { return true; };
        const auto count = [&](std::string &) {
            ++before;
            return true;
        };
        CHECK(swapAppBundle(target, candidate, failNew, error, count) == SwapResult::NotSwapped);
        CHECK(before == 0);

        const auto refuse = [&](std::string &e) {
            ++before;
            e = "no marker";
            return false;
        };
        CHECK(swapAppBundle(target, candidate, pass, error, refuse) == SwapResult::NotSwapped);
        CHECK(before == 1);
        CHECK(error == "no marker");
        CHECK(read(binary) == "old");
    }

    SECTION("swapping back fails too: the original is reported stranded where it now is")
    {
        int calls = 0;
        const BundleCheck failAfter = [&](const fs::path &, std::string &) {
            if (++calls == 2) {
                fs::permissions(candidate.parent_path(), fs::owner_read | fs::owner_exe);
                return false;
            }
            return true;
        };
        const auto result = swapAppBundle(target, candidate, failAfter, error);
        fs::permissions(candidate.parent_path(), fs::owner_all);
        CHECK(result == SwapResult::OriginalStranded);
        CHECK(read(candidate / "Contents" / "MacOS" / "scorbitd") == "old");
        CHECK(error.find("swapping the original back failed") != std::string::npos);
    }
}

TEST_CASE("A bundle is swapped in place only where it can be")
{
    TempDir tmp;
    std::string why;
    CHECK(canSwapInPlace(tmp.path / "A.app", why));
    CHECK_FALSE(canSwapInPlace("/private/var/folders/x/AppTranslocation/y/d/A.app", why));
    CHECK(why.find("translocated") != std::string::npos);
    CHECK_FALSE(canSwapInPlace(tmp.path / "missing" / "A.app", why));
}

TEST_CASE("The refusal probe says why a bundle can't be swapped, until the cause is fixed")
{
    using scorbit::SelfUpdateRefusal;
    TempDir tmp;
    const auto folder = tmp.path / "vpin";
    const auto binary = makeBundle(folder / "A.app", "old");
    CHECK(scorbit::selfUpdateRefusal(binary.string()) == SelfUpdateRefusal::NotRefused);

    fs::permissions(folder, fs::owner_read | fs::owner_exe);
    const auto refusal = scorbit::selfUpdateRefusal(binary.string());
    const auto cRefusal = sb_self_update_refusal(binary.c_str());
    fs::permissions(folder, fs::owner_all);
    CHECK(refusal == SelfUpdateRefusal::FolderNotWritable);
    CHECK(cRefusal == SB_SELF_UPDATE_FOLDER_NOT_WRITABLE);

    // Cleared once the folder can be written again
    CHECK(scorbit::selfUpdateRefusal(binary.string()) == SelfUpdateRefusal::NotRefused);

    SECTION("a path relative to the current directory is checked there")
    {
        const auto previous = fs::current_path();
        fs::current_path(folder);
        const auto relative = scorbit::selfUpdateRefusal("A.app/Contents/MacOS/scorbitd");
        fs::current_path(previous);
        CHECK(relative == SelfUpdateRefusal::NotRefused);
    }

    SECTION("a path relative to a current directory inside the bundle finds the bundle")
    {
        const auto previous = fs::current_path();
        fs::current_path(folder / "A.app");
        fs::permissions(folder, fs::owner_read | fs::owner_exe);
        const auto refused = scorbit::selfUpdateRefusal("Contents/MacOS/scorbitd");
        fs::permissions(folder, fs::owner_all);
        fs::current_path(previous);
        CHECK(refused == SelfUpdateRefusal::FolderNotWritable);
    }

    SECTION("an absolute path is checked even if the current directory is gone")
    {
        const auto previous = fs::current_path();
        const auto gone = tmp.path / "gone";
        fs::create_directories(gone);
        fs::current_path(gone);
        fs::remove(gone);
        fs::permissions(folder, fs::owner_read | fs::owner_exe);
        const auto refused = scorbit::selfUpdateRefusal(binary.string());
        fs::permissions(folder, fs::owner_all);
        fs::current_path(previous);
        CHECK(refused == SelfUpdateRefusal::FolderNotWritable);
    }
    CHECK(scorbit::selfUpdateRefusal("/private/var/folders/x/AppTranslocation/y/d/A.app/Contents/"
                                     "MacOS/scorbitd")
          == SelfUpdateRefusal::Translocated);
}

TEST_CASE("A requirement that can't be parsed gives no check")
{
    std::string error;
    CHECK_FALSE(requirementCheck("this is not a requirement (", error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("The test program accepts no unsigned bundle")
{
    // Unsigned or ad-hoc signed: either it has no designated requirement, or one that only its own
    // code meets, so an unsigned bundle is refused.
    TempDir tmp;
    makeBundle(tmp.path / "A.app", "anything");
    std::string error;
    if (const auto check = runningCodeCheck(error)) {
        CHECK_FALSE(check(tmp.path / "A.app", error));
    }
    CHECK_FALSE(error.empty());
}
#endif
