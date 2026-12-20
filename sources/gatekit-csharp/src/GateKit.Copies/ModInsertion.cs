namespace GateKit.Copies;

public sealed record ModInsertionResult(IReadOnlyList<string> Order, IReadOnlyList<string> Notes, bool Resolved);

public static class ModInsertion
{
    public static ModInsertionResult Plan(IReadOnlyList<string> existing, IReadOnlyList<PackagedMod> installed,
        IReadOnlyList<string> requested, IReadOnlySet<string> seen)
    {
        var comparer = StringComparer.OrdinalIgnoreCase;
        var order = existing.Concat(requested).Distinct(comparer).ToArray();
        var known = order.ToHashSet(comparer);
        var current = existing.ToHashSet(comparer);
        var notes = new List<string>();
        var required = new List<(string Before, string After)>();
        var hints = new List<(string Before, string After)>();
        for (var i = 1; i < existing.Count; i++) required.Add((existing[i - 1], existing[i]));
        foreach (var mod in installed.Where(mod => known.Contains(mod.Module.Uuid)))
        {
            var id = mod.Module.Uuid;
            foreach (var dependency in mod.Module.Dependencies.Where(known.Contains))
                if (!current.Contains(id) || !current.Contains(dependency)) required.Add((dependency, id));
            if (current.Contains(id) || seen.Contains(id)) continue;
            foreach (var target in (mod.Manifest.LoadBefore ?? []).Where(known.Contains)) hints.Add((id, target));
            foreach (var target in (mod.Manifest.LoadAfter ?? []).Where(known.Contains)) hints.Add((target, id));
        }

        string[] Sort(IEnumerable<(string Before, string After)> edges)
        {
            var incoming = order.ToDictionary(id => id, _ => 0, comparer);
            var outgoing = order.ToDictionary(id => id, _ => new HashSet<string>(comparer), comparer);
            foreach (var (before, after) in edges)
                if (outgoing[before].Add(after)) incoming[after]++;
            var remaining = new HashSet<string>(order, comparer);
            var sorted = new List<string>();
            while (remaining.Count > 0)
            {
                var next = order.FirstOrDefault(id => remaining.Contains(id) && incoming[id] == 0);
                if (next is null) break;
                remaining.Remove(next);
                sorted.Add(next);
                foreach (var id in outgoing[next]) incoming[id]--;
            }
            return [.. sorted];
        }

        var mandatory = Sort(required);
        if (mandatory.Length != order.Length)
        {
            notes.Add("Required dependency conflict: " + string.Join(", ", order.Except(mandatory, comparer)));
            return new(existing, notes, false);
        }
        var suggested = Sort(required.Concat(hints));
        if (suggested.Length != order.Length)
        {
            notes.Add("Optional order conflict: " + string.Join(", ", order.Except(suggested, comparer)));
            return new(existing, notes, false);
        }
        foreach (var edge in required.Concat(hints).Distinct().Where(e => !current.Contains(e.Before) || !current.Contains(e.After)))
            notes.Add($"{edge.Before} before {edge.After}");
        return new(suggested, notes, true);
    }
}
