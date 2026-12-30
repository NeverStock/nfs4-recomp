using Nfs4Port;

if (args.Length != 1)
{
    Console.Error.WriteLine("Usage: disc-checks <disc.cue|disc.chd>");
    return 2;
}
var error = DiscCompatibility.Validate(args[0]);
if (error == null) return 0;
Console.Error.WriteLine($"[Disc] {error} {DiscCompatibility.Prompt}");
return 1;
