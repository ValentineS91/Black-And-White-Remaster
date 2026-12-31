// Embedded only in the player-owned Setup. The builder pins the two manifests
// and the ordered data volumes at compile time. Nexus may rename downloads.
internal static class NexusParts
{
    internal static bool Testing;
    private static readonly string[] Parts = { /* DATA_ROWS */ };

    internal static string[] Find(string dir, string manifest, string single, Action<int, int, string> progress)
    {
        if (Testing) return new[] { single };
        string req = Path.Combine(dir, GameRequirements.FileName);
        if (!InstallOwnership.Direct(manifest) || !InstallOwnership.Direct(req) ||
            InstallerCore.ComputeSha256(manifest) != "MANIFEST_SHA" ||
            InstallerCore.ComputeSha256(req) != "REQUIREMENTS_SHA")
            throw new InvalidDataException("Extract the complete Setup ZIP for this version before installing.");

        var paths = new List<string>();
        var files = Directory.GetFiles(dir, "*.zip").Where(InstallOwnership.Direct).ToList();
        foreach (string row in Parts)
        {
            string[] fields = row.Split('\t');
            if (progress != null) progress(0, Parts.Length, "Checking " + fields[2]);
            long size = long.Parse(fields[0], CultureInfo.InvariantCulture);
            string match = files.FirstOrDefault(path =>
                new FileInfo(path).Length == size && InstallerCore.ComputeSha256(path, percent =>
                    { if (progress != null) progress(percent, 100, "Checking " + fields[2] + ", " + percent + "%"); }) == fields[1]);
            if (match == null)
                throw new InvalidDataException("Missing or damaged download: " + fields[2] +
                    ". Put all Data ZIPs beside Setup without extracting them. Use the same version for every part.");
            paths.Add(match);
            files.Remove(match);
        }
        return paths.ToArray();
    }
}
