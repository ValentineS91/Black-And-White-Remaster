using System;
using System.Globalization;
using System.IO;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;

namespace ReturnToEden
{
    internal sealed class WeatherPresetInfo
    {
        internal int Preset, Rain, Snow, Clouds, CloudHeight, LightningLo, LightningHi, StrikeLo, StrikeHi;
        internal double Darkness;
        internal string Description;
    }

    internal static class RealWeatherService
    {
        static readonly Regex SuccessFalse = new Regex("\"success\"\\s*:\\s*false", RegexOptions.IgnoreCase);

        static bool TryExtractDouble(string json, string key, out double value)
        {
            value = 0;
            if (String.IsNullOrEmpty(json)) return false;
            Match m = Regex.Match(json, "\"" + Regex.Escape(key) + "\"\\s*:\\s*\"?(-?[0-9]+(?:\\.[0-9]+)?)\"?", RegexOptions.IgnoreCase);
            if (!m.Success) return false;
            return Double.TryParse(m.Groups[1].Value, NumberStyles.Float, CultureInfo.InvariantCulture, out value) &&
                !Double.IsNaN(value) && !Double.IsInfinity(value);
        }

        static string ExtractString(string json, string key)
        {
            if (String.IsNullOrEmpty(json)) return "";
            Match m = Regex.Match(json, "\"" + Regex.Escape(key) + "\"\\s*:\\s*\"([^\"]{1,64})\"", RegexOptions.IgnoreCase);
            return m.Success ? m.Groups[1].Value.Trim() : "";
        }

        // 18 Dec 2026: positions leave the PC rounded to two decimal places (about 1 km), never at the precision typed
        // or returned by the IP lookup.
        internal static string ServiceCoordinate(double value)
        {
            double rounded = Math.Round(value, 2, MidpointRounding.AwayFromZero);
            if (rounded == 0) rounded = 0; // no "-0.00"
            return rounded.ToString("F2", CultureInfo.InvariantCulture);
        }

        internal static bool TryParseCoordinates(string input, out double lat, out double lon)
        {
            lat = 0; lon = 0;
            if (String.IsNullOrWhiteSpace(input)) return false;
            string[] parts = input.Split(',');
            if (parts.Length != 2) return false;
            if (!Double.TryParse(parts[0].Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out lat) ||
                !Double.TryParse(parts[1].Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out lon))
                return false;
            return !Double.IsNaN(lat) && !Double.IsInfinity(lat) && !Double.IsNaN(lon) && !Double.IsInfinity(lon) &&
                lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0;
        }

        internal static bool TryParseOpenMeteoGeo(string json, out double lat, out double lon, out string place)
        {
            lat = 0; lon = 0; place = "";
            if (String.IsNullOrWhiteSpace(json)) return false;
            int idx = json.IndexOf("\"results\"", StringComparison.OrdinalIgnoreCase);
            if (idx < 0) return false;
            int brace = json.IndexOf('{', idx);
            if (brace < 0) return false;
            int end = json.IndexOf('}', brace);
            string block = end > brace ? json.Substring(brace, end - brace + 1) : json.Substring(brace);
            if (!TryExtractDouble(block, "latitude", out lat) || !TryExtractDouble(block, "longitude", out lon)) return false;
            if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;
            string name = ExtractString(block, "name");
            string country = ExtractString(block, "country");
            place = name.Length > 0 && country.Length > 0 ? name + ", " + country : (name.Length > 0 ? name : country);
            return true;
        }

        internal static bool TryParseGeo(string json, out double lat, out double lon, out string place)
        {
            lat = 0; lon = 0; place = "";
            if (String.IsNullOrWhiteSpace(json) || SuccessFalse.IsMatch(json)) return false;
            if (!TryExtractDouble(json, "latitude", out lat) || !TryExtractDouble(json, "longitude", out lon)) return false;
            if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;
            string city = ExtractString(json, "city");
            string country = ExtractString(json, "country");
            place = city.Length > 0 && country.Length > 0 ? city + ", " + country : (city.Length > 0 ? city : country);
            return true;
        }

        internal static bool TryParseOpenMeteo(string json, out double tempC, out int wmo, out double windMs, out double windDirDeg, out double cloudCover)
        {
            tempC = 12.0; wmo = 0; windMs = 2.0; windDirDeg = 0.0; cloudCover = 0.0;
            if (String.IsNullOrWhiteSpace(json)) return false;
            int idx = json.IndexOf("\"current\"", StringComparison.OrdinalIgnoreCase);
            if (idx < 0) return false;
            // Skip "current_units" if it appears before "current"
            while (idx >= 0 && idx + 9 < json.Length && json[idx + 9] == '_') {
                idx = json.IndexOf("\"current\"", idx + 9, StringComparison.OrdinalIgnoreCase);
            }
            if (idx < 0) return false;
            int brace = json.IndexOf('{', idx);
            if (brace < 0) return false;
            int end = json.IndexOf('}', brace);
            string block = end > brace ? json.Substring(brace, end - brace + 1) : json.Substring(brace);
            double wmoD;
            if (!TryExtractDouble(block, "weather_code", out wmoD)) return false;
            if (!TryExtractDouble(block, "temperature_2m", out tempC)) tempC = 12.0;
            if (!TryExtractDouble(block, "wind_speed_10m", out windMs)) windMs = 2.0;
            if (!TryExtractDouble(block, "wind_direction_10m", out windDirDeg)) windDirDeg = 0.0;
            if (!TryExtractDouble(block, "cloud_cover", out cloudCover)) cloudCover = 0.0;
            wmo = (int)Math.Round(wmoD);
            return wmo >= 0 && wmo <= 99;
        }

        internal static WeatherPresetInfo MapWmoToPreset(int code)
        {
            switch (code) {
                case 0: return new WeatherPresetInfo { Preset = 0, Description = "Clear sky", CloudHeight = 277 };
                case 1: return new WeatherPresetInfo { Preset = 1, Description = "Mainly clear", CloudHeight = 277 };
                case 2: return new WeatherPresetInfo { Preset = 4, Description = "Partly cloudy", Darkness = 0.10, Clouds = 4, CloudHeight = 277 };
                case 3: return new WeatherPresetInfo { Preset = 8, Description = "Overcast", Darkness = 0.45, Clouds = 12, CloudHeight = 80 };
                case 45: case 48: return new WeatherPresetInfo { Preset = 8, Description = "Fog", Darkness = 0.50, Clouds = 14, CloudHeight = 80 };
                case 51: case 53: case 55: return new WeatherPresetInfo { Preset = 9, Description = "Drizzle", Rain = 40, Darkness = 0.20, Clouds = 3, CloudHeight = 180 };
                case 56: case 57: case 66: case 67: return new WeatherPresetInfo { Preset = 7, Description = "Freezing rain/sleet", Rain = 30, Snow = 30, Darkness = 0.35, Clouds = 4, CloudHeight = 215 };
                case 61: case 80: return new WeatherPresetInfo { Preset = 2, Description = "Light rain", Rain = 45, Darkness = 0.25, Clouds = 4, CloudHeight = 200 };
                case 63: case 81: return new WeatherPresetInfo { Preset = 6, Description = "Moderate rain", Rain = 70, Darkness = 0.45, Clouds = 6, CloudHeight = 110 };
                case 65: case 82: return new WeatherPresetInfo { Preset = 5, Description = "Heavy rain", Rain = 100, Darkness = 0.80, Clouds = 10, CloudHeight = 145, LightningLo = 8, LightningHi = 20 };
                case 71: case 77: case 85: return new WeatherPresetInfo { Preset = 3, Description = "Light snow", Snow = 50, Darkness = 0.20, Clouds = 4, CloudHeight = 120 };
                case 73: return new WeatherPresetInfo { Preset = 11, Description = "Heavy snow", Snow = 90, Darkness = 0.35, Clouds = 6, CloudHeight = 140 };
                case 75: case 86: return new WeatherPresetInfo { Preset = 10, Description = "Blizzard", Snow = 100, Darkness = 0.90, Clouds = 10, CloudHeight = 90, LightningLo = 10, LightningHi = 15 };
                case 95: case 96: case 99: return new WeatherPresetInfo { Preset = 5, Description = "Thunderstorm", Rain = 100, Darkness = 1.00, Clouds = 10, CloudHeight = 145, LightningLo = 2, LightningHi = 12, StrikeLo = 8, StrikeHi = 20 };
                default: return new WeatherPresetInfo { Preset = 12, Description = "WMO " + code.ToString(CultureInfo.InvariantCulture), CloudHeight = 200 };
            }
        }

        internal static string BuildWeatherIni(double lat, double lon, double tempC, int wmo, double windMs, double windDirDeg, double cloudCover, DateTimeOffset nowUtc)
        {
            CultureInfo inv = CultureInfo.InvariantCulture;
            WeatherPresetInfo p = MapWmoToPreset(wmo);
            double rad = (windDirDeg + 180.0) * Math.PI / 180.0;
            double windScale = Math.Min(35.0, Math.Max(2.0, windMs * 1.8));
            int windX = (int)Math.Round(Math.Sin(rad) * windScale);
            int windZ = (int)Math.Round(Math.Cos(rad) * windScale);
            long unixNow = (long)(nowUtc.UtcDateTime - new DateTime(1970, 1, 1, 0, 0, 0, DateTimeKind.Utc)).TotalSeconds;
            string isoNow = nowUtc.UtcDateTime.ToString("yyyy-MM-ddTHH:mm:ssZ", inv);
            StringBuilder sb = new StringBuilder();
            sb.AppendLine("; Generated by Black & White RTX launcher from Open-Meteo");
            sb.AppendLine("[real_weather]");
            sb.AppendLine("updated_utc=" + unixNow.ToString(inv));
            sb.AppendLine("updated_iso=" + isoNow);
            sb.AppendLine("wmo_code=" + wmo.ToString(inv));
            sb.AppendLine("preset=" + p.Preset.ToString(inv));
            sb.AppendLine("description=" + p.Description);
            sb.AppendLine("temperature_c=" + tempC.ToString("F1", inv));
            sb.AppendLine("cloud_cover=" + cloudCover.ToString("F0", inv));
            sb.AppendLine("rain=" + p.Rain.ToString(inv));
            sb.AppendLine("snow=" + p.Snow.ToString(inv));
            sb.AppendLine("darkness=" + p.Darkness.ToString("F2", inv));
            sb.AppendLine("clouds=" + p.Clouds.ToString(inv));
            sb.AppendLine("cloud_height=" + p.CloudHeight.ToString(inv));
            sb.AppendLine("lightning_lo=" + p.LightningLo.ToString(inv));
            sb.AppendLine("lightning_hi=" + p.LightningHi.ToString(inv));
            sb.AppendLine("strike_lo=" + p.StrikeLo.ToString(inv));
            sb.AppendLine("strike_hi=" + p.StrikeHi.ToString(inv));
            sb.AppendLine("wind_x=" + windX.ToString(inv));
            sb.AppendLine("wind_z=" + windZ.ToString(inv));
            sb.AppendLine("radius=1500");
            return sb.ToString();
        }

        static string FetchText(string url, int timeoutMs)
        {
            // Enable TLS 1.2 on .NET Framework 4.0 runtimes.
            ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072;
            HttpWebRequest req = (HttpWebRequest)WebRequest.Create(url);
            req.Method = "GET";
            req.Timeout = timeoutMs;
            req.ReadWriteTimeout = timeoutMs;
            req.UserAgent = "BlackWhiteRTX/0.7";
            req.Accept = "application/json";
            using (HttpWebResponse resp = (HttpWebResponse)req.GetResponse())
            using (Stream stream = resp.GetResponseStream())
            using (StreamReader reader = new StreamReader(stream, Encoding.UTF8)) {
                char[] buf = new char[16384];
                int n = reader.Read(buf, 0, buf.Length);
                return n > 0 ? new string(buf, 0, n) : "";
            }
        }

        static bool ResolveLocation(string locationOverride, out double lat, out double lon, out string place, out string error)
        {
            lat = 0; lon = 0; place = ""; error = "";
            CultureInfo inv = CultureInfo.InvariantCulture;
            if (!String.IsNullOrWhiteSpace(locationOverride)) {
                string trimmed = locationOverride.Trim();
                if (TryParseCoordinates(trimmed, out lat, out lon)) {
                    place = lat.ToString("F2", inv) + ", " + lon.ToString("F2", inv);
                    return true;
                }
                try {
                    string geoUrl = "https://geocoding-api.open-meteo.com/v1/search?name=" +
                        Uri.EscapeDataString(trimmed) + "&count=1&language=en&format=json";
                    string geoJson = FetchText(geoUrl, 6000);
                    if (TryParseOpenMeteoGeo(geoJson, out lat, out lon, out place)) {
                        if (String.IsNullOrWhiteSpace(place)) place = trimmed;
                        return true;
                    }
                    error = "Location \"" + trimmed + "\" was not found.";
                    return false;
                } catch (Exception ex) {
                    error = "Could not look up \"" + trimmed + "\" (" + ex.GetType().Name + ").";
                    return false;
                }
            }
            foreach (string geoUrl in new[] { "https://ipwho.is/", "https://get.geojs.io/v1/ip/geo.json" }) {
                try {
                    string geoJson = FetchText(geoUrl, 6000);
                    if (TryParseGeo(geoJson, out lat, out lon, out place)) return true;
                } catch { }
            }
            error = "Unable to locate via IP (offline or blocked).";
            return false;
        }

        internal static string FetchSummary(string locationOverride)
        {
            try {
                double lat, lon;
                string place, err;
                if (!ResolveLocation(locationOverride, out lat, out lon, out place, out err))
                    return "Weather: " + err;
                CultureInfo inv = CultureInfo.InvariantCulture;
                string url = "https://api.open-meteo.com/v1/forecast?latitude=" + ServiceCoordinate(lat) +
                    "&longitude=" + ServiceCoordinate(lon) +
                    "&current=temperature_2m,weather_code,wind_speed_10m,wind_direction_10m,cloud_cover,precipitation,rain,snowfall&wind_speed_unit=ms";
                string weatherJson = FetchText(url, 8000);
                double tempC, windMs, windDirDeg, cloudCover;
                int wmo;
                if (!TryParseOpenMeteo(weatherJson, out tempC, out wmo, out windMs, out windDirDeg, out cloudCover))
                    return "Weather: unexpected Open-Meteo response.";
                WeatherPresetInfo p = MapWmoToPreset(wmo);
                string where = String.IsNullOrWhiteSpace(place) ? (lat.ToString("F2", inv) + ", " + lon.ToString("F2", inv)) : place;
                return "Weather: " + where + " · " + tempC.ToString("F1", inv) + " °C · " + p.Description + " · data by Open-Meteo.com"; // credit asked for by its CC BY 4.0 licence
            } catch (Exception ex) {
                return "Weather unavailable (" + ex.GetType().Name + ").";
            }
        }

        internal static bool RefreshNow(LauncherPaths paths, string locationOverride = "")
        {
            if (paths == null || !Directory.Exists(paths.Game)) return false;
            try {
                double lat, lon;
                string place, err;
                if (!ResolveLocation(locationOverride, out lat, out lon, out place, out err)) {
                    paths.Log("Real weather skipped: " + err + " Using native weather cycle.");
                    return false;
                }
                CultureInfo inv = CultureInfo.InvariantCulture;
                string url = "https://api.open-meteo.com/v1/forecast?latitude=" + ServiceCoordinate(lat) +
                    "&longitude=" + ServiceCoordinate(lon) +
                    "&current=temperature_2m,weather_code,wind_speed_10m,wind_direction_10m,cloud_cover,precipitation,rain,snowfall&wind_speed_unit=ms";
                string weatherJson = FetchText(url, 8000);
                double tempC, windMs, windDirDeg, cloudCover;
                int wmo;
                if (!TryParseOpenMeteo(weatherJson, out tempC, out wmo, out windMs, out windDirDeg, out cloudCover)) {
                    paths.Log("Real weather skipped: unexpected Open-Meteo response; using native weather cycle.");
                    return false;
                }
                string ini = BuildWeatherIni(lat, lon, tempC, wmo, windMs, windDirDeg, cloudCover, DateTimeOffset.UtcNow);
                string target = LauncherPaths.Child(paths.Game, "weather-live.ini");
                LauncherPaths.RejectLink(target);
                AtomicText.Write(target, ini);
                WeatherPresetInfo p = MapWmoToPreset(wmo);
                paths.Log("Real weather updated: WMO " + wmo.ToString(inv) + " (" + p.Description + "), " +
                    tempC.ToString("F1", inv) + "C, preset " + p.Preset.ToString(inv) + ".");
                return true;
            } catch (Exception error) {
                paths.Log("Real weather unavailable (" + error.GetType().Name + "); using native weather cycle.");
                return false;
            }
        }

        internal static void TriggerRefreshAsync(LauncherPaths paths, string locationOverride = "")
        {
            Task.Run(() => RefreshNow(paths, locationOverride));
        }
    }
}
