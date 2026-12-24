using System.Text;
using N2;

/// <summary>What the C# compiler makes of the structs, for harness.c to compare with the C compiler's</summary>
static unsafe partial class Layout
{
    private static readonly StringBuilder Lines = new();

    private static void Add(string name, long offset, int size) => Lines.Append($"{name} {offset} {size}\n");

    /// <summary>layout(buffer): fills it with the lines and returns how many bytes there are</summary>
    public static Result Copy(Arguments arguments)
    {
        Lines.Clear();
        All();
        var bytes = Encoding.ASCII.GetBytes(Lines.ToString());
        bytes.CopyTo(arguments.Buffer<byte>(0));
        return (long)bytes.Length;
    }
}
