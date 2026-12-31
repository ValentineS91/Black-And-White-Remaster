using System;
using System.IO;
using System.Windows.Forms;

namespace ReturnToEden
{
    // Presentation only. The caller stages and validates the archive before asking.
    internal static class SaveMessages
    {
        internal const string Invitation = "Classic and Enhanced share saves on this account.\r\nBack up before switching editions.";
        internal const string BusyClose = "Wait for the backup or restore to finish.";
        internal const MessageBoxDefaultButton RestoreDefault = MessageBoxDefaultButton.Button2; // Cancel in OKCancel

        internal static string BackupCreated(string file, bool enhanced, string issue = "")
        {
            if (issue.Length != 0)
                return issue + "\r\n\r\nThe launcher cannot restore this copy. Keep your original files and any earlier backups. " +
                    "Make a new backup in the installation where you last played.\r\n\r\nPartial copy saved in\r\n" + file;
            string text = "Backup saved in\r\n" + file;
            if (enhanced)
                text += "\r\n\r\nOnly available creature files from this installation can be included. " +
                    "For a creature trained in Classic, make a backup in Classic.";
            return text;
        }

        static string Count(int number, string item)
        {
            return number + " " + item + (number == 1 ? "" : "s");
        }

        internal static string RestorePrompt(string zip, RestorePlan plan, int conflicts, bool enhanced)
        {
            string text = "Restore from " + Path.GetFileName(zip) + "?\r\n\r\n";
            if (enhanced) text += "Classic and Enhanced share saves and profiles on this account.\r\n";
            text += Count(plan.Files.Length, "save file") + " in the backup. " +
                Count(conflicts, "matching save file") + " will be replaced.";
            ProfileState state = plan.Profiles;
            if (state != null) {
                text += "\r\n" + Count(state.Profiles.Count, "offline profile") + " and " +
                    Count(state.CreatureFiles.Count, "creature file") + " in the backup.";
                if (state.Profiles.Count > 0)
                    text += state.CreatureFiles.Count > 0
                        ? " Matching profile details and creature files may be overwritten."
                        : " Matching profile details may be overwritten.";
                text += state.Current == null || ProfileState.WideString(state.Current.Bytes, 48).Length == 0
                    ? "\r\nThis clears the selected profile. No profile is deleted."
                    : "\r\nThe profile selected in the backup will become active.";
                if (state.ReferencedCreatures().Count > state.CreatureFiles.Count)
                    text += "\r\nSome referenced creature files are missing from this backup.";
            }
            if (plan.CoverageNotice.Length != 0) text += "\r\n\r\n" + plan.CoverageNotice;
            if (plan.AbsentNotice.Length != 0) text += "\r\n\r\n" + plan.AbsentNotice;
            return text + "\r\n\r\nThe launcher will back up your current progress first. " +
                "Other save files and unrelated profiles will stay in place.";
        }

        internal static string Restored(RestoreResult result)
        {
            return "Restored " + Count(result.RestoredFiles, "save file") + ", " +
                Count(result.RestoredProfiles, "offline profile") + " and " +
                Count(result.RestoredCreatures, "creature file") +
                ".\r\n\r\nSafety copy made before restoring\r\n" + result.CurrentBackup +
                (result.SafetyNotice.Length == 0 ? "" : "\r\n\r\n" + result.SafetyNotice);
        }
    }
}
