// How many forms a language has for things that are counted, and which of them a number takes. A language's
// file says it the way translations of other programs do, in what they call Plural-Forms:
//
//   nplurals=2; plural=(n != 1);
//
// The rule is C, of which this takes numbers, n, brackets and ?: || && == != < > <= >= %. The panel has the
// same rule compiled in (tools\New-Words.ps1), and tools\Languages.psm1 compiles this file to check it: so it
// stands alone, and is strict.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.RegularExpressions;

namespace TbfSettings;

public sealed class Plurals
{
    const int Most = 6;           // forms, as many as Arabic has
    const int LongestRule = 400;  // which also bounds how deep the reading of it goes

    static readonly string[][] Levels = [["||"], ["&&"], ["==", "!="], ["<=", ">=", "<", ">"], ["%"]];  // loosest first

    public static Plurals English { get; } = new("nplurals=2; plural=(n != 1);");

    public int Forms { get; }
    public string Rule { get; }  // in C, of what is known to be harmless there

    readonly List<string> tokens;
    readonly Func<long, long> form;
    int at;

    // Throws a FormatException that says what is wrong with it.
    public Plurals(string said)
    {
        var parts = Regex.Match(said, @"^\s*nplurals\s*=\s*(\d)\s*;\s*plural\s*=\s*([^;]+?)\s*;?\s*$");
        if (!parts.Success) throw new FormatException("it is not of the shape “nplurals=2; plural=(n != 1);”");
        Forms = parts.Groups[1].Value[0] - '0';
        if (Forms is < 1 or > Most) throw new FormatException($"nplurals can be from 1 to {Most}");
        var rule = parts.Groups[2].Value;
        if (rule.Length > LongestRule) throw new FormatException("the rule is too long");
        tokens = Regex.Matches(rule, @"\s*(\d+|n(?!\w)|\|\||&&|[=!<>]=|[<>%?:()]|\S)").Select(found => found.Groups[1].Value).ToList();
        Rule = string.Join(" ", tokens);
        form = Choice();
        if (at < tokens.Count) throw Unexpected();
        for (var n = 0; n <= 1000; n++)
            if (form(n) < 0 || form(n) >= Forms)
                throw new FormatException($"for {n} it says form {form(n)}, and with nplurals={Forms} they go from 0 to {Forms - 1}");
    }

    // From 0.
    public int Of(int number) => (int)Math.Clamp(form(Math.Abs((long)number)), 0, Forms - 1);

    string Next => at < tokens.Count ? tokens[at] : "";
    bool Take(string token)
    {
        if (Next != token) return false;
        at++;
        return true;
    }
    FormatException Unexpected() => new(Next == "" ? "the rule ends too early" : $"“{Next}” does not belong there in the rule");

    Func<long, long> Choice()
    {
        var asked = Level(0);
        if (!Take("?")) return asked;
        var yes = Choice();
        if (!Take(":")) throw Unexpected();
        var no = Choice();
        return n => asked(n) != 0 ? yes(n) : no(n);
    }

    Func<long, long> Level(int level)
    {
        if (level == Levels.Length) return Single();
        var left = Level(level + 1);
        while (Levels[level].Contains(Next))
        {
            var sign = tokens[at++];
            // Never by nothing: it would end the program that asks, and the panel's is Explorer.
            if (sign == "%" && (!long.TryParse(Next, out var by) || by == 0)) throw new FormatException("after % comes a number other than 0");
            left = Joined(left, sign, Level(level + 1));
        }
        return left;
    }

    static Func<long, long> Joined(Func<long, long> left, string sign, Func<long, long> right) => sign switch
    {
        "||" => n => left(n) != 0 || right(n) != 0 ? 1 : 0,
        "&&" => n => left(n) != 0 && right(n) != 0 ? 1 : 0,
        "==" => n => left(n) == right(n) ? 1 : 0,
        "!=" => n => left(n) != right(n) ? 1 : 0,
        "<=" => n => left(n) <= right(n) ? 1 : 0,
        ">=" => n => left(n) >= right(n) ? 1 : 0,
        "<" => n => left(n) < right(n) ? 1 : 0,
        ">" => n => left(n) > right(n) ? 1 : 0,
        _ => n => left(n) % right(n),
    };

    Func<long, long> Single()
    {
        if (Take("n")) return n => n;
        if (Take("("))
        {
            var inner = Choice();
            return Take(")") ? inner : throw Unexpected();
        }
        if (Next.Length is 0 or > 9 || !Next.All(char.IsAsciiDigit)) throw Unexpected();
        // C reads a number that starts with 0 by eights.
        if (Next.Length > 1 && Next[0] == '0') throw Unexpected();
        var number = long.Parse(tokens[at++]);
        return _ => number;
    }
}
