// Embedded only in the Setup for owners of the game. The builder pins both lists beside Setup at compile time.
// payload.manifest in turn certifies every file of the remaster.
internal static class PinnedLists
{
    internal static bool Testing;

    internal static void Check(string dir)
    {
        if (Testing) return;
        foreach (string[] pin in new[] { new[] { "payload.manifest", "MANIFEST_SHA" },
                                         new[] { GameRequirements.FileName, "REQUIREMENTS_SHA" } })
        {
            string path = Path.Combine(dir, pin[0]);
            // Double-clicking Setup inside the ZIP makes Windows unpack that one program and nothing else.
            if (!File.Exists(path))
                throw new InvalidDataException("Setup needs the other files of the download beside it.\n" + LooseFiles.Extract);
            if (InstallerCore.ComputeSha256(path) != pin[1])
                throw new InvalidDataException(pin[0] + " beside Setup was changed or belongs to another version.\n" + LooseFiles.Extract);
        }
    }
}
