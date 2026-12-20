using System.Text.Json;
using GateKit.Home;

namespace Geometry;

internal static class AnimationKeys
{
    public static void Write(string database, string pattern, string output)
    {
        using var db = HomeDatabase.OpenReadOnly(database);
        using var command = db.CreateCommand();
        command.CommandText = """
            SELECT o.id,o.key,o.name,n.name,a.value
            FROM objects o JOIN attrs a ON a.object_id=o.id JOIN names n ON n.id=a.attr_id
            WHERE o.name GLOB $pattern AND n.name IN ('Events.ID','Events.Time','SkeletonResource')
            ORDER BY o.id,a.rowid
            """;
        command.Parameters.AddWithValue("$pattern", pattern);
        using var result = command.ExecuteReader();
        var records = new List<Animation>();
        string? key = null;
        long last = -1;
        Animation? current = null;
        while (result.Read())
        {
            long id = result.GetInt64(0);
            if (id != last)
            {
                last = id;
                current = new Animation(result.GetString(1), result.GetString(2));
                records.Add(current);
                key = null;
            }
            string field = result.GetString(3), value = result.GetString(4);
            switch (field)
            {
                case "SkeletonResource": current!.Skeleton = value; break;
                case "Events.ID": key = value; break;
                case "Events.Time" when key != null:
                    current!.Events.Add(new AnimationEvent(key,double.Parse(value,System.Globalization.CultureInfo.InvariantCulture)));
                    key = null;
                    break;
            }
        }
        File.WriteAllText(output,JsonSerializer.Serialize(records.Where(r => r.Events.Count > 0).OrderBy(r => r.Name),
            new JsonSerializerOptions { WriteIndented = true }));
    }
    sealed record Animation(string Resource, string Name)
    {
        public string? Skeleton { get; set; }
        public List<AnimationEvent> Events { get; } = [];
    }
    sealed record AnimationEvent(string Key, double Time);
}
