using System.Text;
using Nfs4Port;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Memory;

internal static class PromptTextChecks
{
    internal static void Run()
    {
        var memory = new PSMemory();
        const uint address = 0x80022000;

        void Check(string text, string token = "", ushort expectedAction = 0, int advance = 0)
        {
            var bytes = Encoding.ASCII.GetBytes(text + "\0");
            memory.LoadBytes(address, bytes);
            int first = text.IndexOf(token, StringComparison.Ordinal);
            if (first < 0) throw new InvalidOperationException($"Missing test token in {text}");
            for (int i = 0; i < bytes.Length; ++i)
            {
                bool inside = i >= first && i < first + token.Length;
                bool found = PromptText.TryGet(memory, address + (uint)i, bytes[i], out ushort action, out int width);
                if (found != inside || action != (inside ? expectedAction : 0) || width != (i == first ? advance : 0))
                    throw new InvalidOperationException($"Incorrect prompt at {i} in {text}");
            }
        }

        Check("PRESS X TO BUY", "X", Controller.Cross, 12);
        Check("press x to select", "x", Controller.Cross, 11);
        Check("PRESS X OR I TO SELECT", "X", Controller.Cross, 12);
        Check("PRESS R1 WHEN FINISHED", "R1", Controller.R1, 21);
        Check("press r1 when finished", "r1", Controller.R1, 20);
        Check("[+L1] POLICE BACK-UP", "L1", Controller.L1, 20);
        Check("lights (+l1)", "l1", Controller.L1, 19);
        Check("PRESS START BUTTON TO UPDATE", "START", Controller.Start, 56);
        Check("PRESS START", "START", Controller.Start, 56);
        Check("start button to update", "start", Controller.Start, 49);
        Check("RESTART RACE");
        Check("- START RACE");
        Check("PRESS X");
        Check("R1 L1 X");
        Check("PLAYER 1");
        Check("CLK-GTR");
        Check("TRACK SELECT");
        Check("ARE YOU SURE YOU WANT TO BUY THIS CAR?");
        Check("YES");
        Check("NO");
        Console.WriteLine("Verified inline prompts, wrapped words and ordinary menu text.");
    }
}
