-- The setup screen: its texts in English. Written for this repository. All of them are here, so
-- another language is another file and one line in the manifest. A key without a text is shown
-- as [[key]] and logged.

BootstrapStrings = {}

BootstrapStrings.language = "en"

BootstrapStrings.keys = {
    -- Without a name, for the picture is beside it.
    ["setup.title"]       = "Welcome, commander!",
    ["setup.title.again"] = "OpenSupcom setup",

    -- The same in every language.
    ["brand.url"]     = "opensupcom.org",

    -- This screen is nothing unusual.
    ["setup.intro"]   = "Tell OpenSupcom where your Supreme Commander: Forged Alliance files are. To come back here later, use the OpenSupcom box in the main menu, or hold the Option key while OpenSupcom starts.",
    ["setup.intro.again"] = "What OpenSupcom plays with, and how it starts. You also get here when you hold the Option key while it starts.",

    ["field.fa.label"] = "Forged Alliance folder",
    ["field.fa.help"]  = "The folder your Forged Alliance installation is in. OpenSupcom reads it and never modifies it.",

    ["field.faf.label"] = "FAF data folder (optional)",
    ["field.faf.help"]  = "Only needed to play with FAF content: the folder of the FAF client, with bin and gamedata in it. OpenSupcom writes one small file here.",

    ["button.browse"]      = "Browse...",
    ["button.browse.help"] = "Pick a folder using your system's folder chooser.",

    ["choice.retail.label"] = "Forged Alliance only",
    ["choice.retail.help"]  = "Play the retail game. FAF is not required and never has to be installed.",

    ["choice.faf.label"] = "Forged Alliance and FAF",
    ["choice.faf.help"]  = "Play with FAF content as well. Needs both folders above.",

    ["choice.fullscreen.label"] = "Start in full screen",
    ["choice.fullscreen.help"]  = "Control-Command-F changes it while you play.",

    ["button.ground.low"]    = "Detail of the ground: low",
    ["button.ground.normal"] = "Detail of the ground: normal",
    ["button.ground.high"]   = "Detail of the ground: high",

    ["button.apply"]      = "Continue",
    ["button.apply.help"] = "Save these settings and start OpenSupcom.",

    ["button.quit"]      = "Quit",
    ["button.quit.help"] = "Close OpenSupcom without saving.",
    ["button.back"]      = "Back",

    ["log.title"]    = "If something goes wrong:",
    -- And after it the folder, where the system could not open it.
    ["log.at"]       = "The log is in ",
    ["button.log"]   = "Show the log",
    ["choice.log.label"] = "Detailed log for the next start",

    ["status.ready"]   = "Ready to continue.",
    ["status.blocked"] = "Something above still needs your attention.",
    ["status.busy"]    = "Waiting for the folder chooser...",

    ["hint.keys"]       = "Tab moves between items, Enter chooses, Escape quits.",
    ["hint.keys.again"] = "Tab moves between items, Enter chooses, Escape goes back.",

    -- -- What was found --
    ["discovery.title"] = "Found on this computer",
    -- A sentence, so that it does not look as if it were still searching.
    ["discovery.empty"] = "Nothing in the usual places. Type a folder on the right, or use Browse.",

    -- With the words below in one line.
    ["discovery.kind.fa"]  = "Forged Alliance",
    ["discovery.kind.faf"] = "FAF data",

    -- By the host's own text (content/discovery.hpp).
    ["discovery.found.fafClient"] = "from your FAF client settings",
    ["discovery.found.steam"]     = "in a Steam library",
    ["discovery.found.common"]    = "in the usual place",

    -- There, but something is missing in it.
    ["discovery.incomplete"] = "incomplete",

    -- -- What the folder is --
    ["recognised.retail"]  = "Recognised: Forged Alliance",
    ["recognised.faf"]     = "Recognised: Forged Alliance Forever",
    ["recognised.unknown"] = "Not recognised as a Forged Alliance folder.",
    ["recognised.none"]    = "No folder chosen yet.",

    -- By the codes that the host gives. Its own words for all others.
    ["diag.fa_path_unset"] =
        "Choose your Forged Alliance folder to continue.",
    -- The wrong folder. What one can choose by mistake is told from what is
    -- missing in it, and each says what the right one looks like.
    ["diag.fa_path_not_found"] = "There is no such folder.",
    ["diag.fa_path_not_directory"] = "That is a file. Choose the folder that it is in.",
    ["diag.fa_path_unreadable"] =
        "That folder cannot be read. macOS: Privacy & Security > Files and Folders.",
    ["diag.fa_root_missing_gamedata"] =
        "Not the game's folder: the right one has a folder named gamedata in it.",
    ["diag.fa_root_no_archives"] =
        "The gamedata folder in there is empty. Copy the whole installed game.",
    ["diag.fa_root_missing_system_files"] =
        "Some of the game's files are missing in there. Copy the whole installed game.",
    ["diag.fa_root_not_forged_alliance"] =
        "That is the first Supreme Commander. OpenSupcom needs Forged Alliance.",
    ["diag.fa_root_actually_faf"] =
        "That is the FAF data folder. The first field is for the game's own folder.",
    ["diag.faf_path_not_found"] = "There is no such FAF data folder.",
    ["diag.faf_path_not_directory"] = "The FAF data folder is a file. Choose the folder it is in.",
    ["diag.faf_path_unreadable"] =
        "The FAF folder cannot be read. macOS: Privacy & Security > Files and Folders.",
    ["diag.faf_root_no_archives"] =
        "Not the FAF data folder: the right one has bin and gamedata in it.",
    ["diag.faf_root_no_faf_markers"] =
        "That is not FAF's folder but the game's. The right one has files ending in .nx2.",
    ["diag.faf_root_no_init"] =
        "bin/init_faf.lua is missing in the FAF folder. Copy its bin folder as well.",
    ["diag.roots_swapped"] = "The two folders are in each other's place.",
    ["diag.roots_identical"] = "Both fields name the same folder. FAF has one of its own.",

    ["diag.faf_path_unset_for_faf_profile"] =
        "Choose a FAF data folder, or switch to Forged Alliance only.",
    ["diag.faf_root_not_recordable"] =
        "OpenSupcom cannot write to that FAF folder, so it cannot record where Forged Alliance is.",
    ["diag.profile_unchosen"] =
        "Choose whether to play Forged Alliance only, or Forged Alliance with FAF.",
    ["diag.validator_not_implemented"] =
        "Folder checking is not available in this build yet.",
    ["diag.persist_not_implemented"] =
        "Saving settings is not available in this build yet.",
}

-- Never raises an error.
function BootstrapStrings.get(key)
    local text = BootstrapStrings.keys[key]
    if text == nil then
        Bootstrap.Log("warn", "no string for key '" .. tostring(key) .. "'")
        return "[[" .. tostring(key) .. "]]"
    end
    return text
end

function BootstrapStrings.has(key)
    return BootstrapStrings.keys[key] != nil
end
