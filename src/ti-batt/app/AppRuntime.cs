using Microsoft.Windows.ApplicationModel.DynamicDependency;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using Windows.Management.Deployment;

internal static partial class AppRuntime
{
    [ModuleInitializer]
    internal static void Initialize()
    {
        try
        {
            if (Start(out _)) return;
            string path = Path.Combine(AppContext.BaseDirectory, Package);
            using var stream = File.OpenRead(path);
            if (Convert.ToHexString(SHA256.HashData(stream)) != Hash)
                throw new InvalidDataException(Package);
            WinRT.ComWrappersSupport.InitializeComWrappers();
            new PackageManager().AddPackageAsync(new Uri(path), null, DeploymentOptions.None)
                .AsTask().GetAwaiter().GetResult();
            if (!Start(out int error)) Marshal.ThrowExceptionForHR(error);
        }
        catch (Exception ex)
        {
            MessageBoxW(0, $"Windows App Runtime {Version} (0x{ex.HResult:X8})\n{ex.Message}", "WoA", 0x10);
            Environment.Exit(ex.HResult);
        }
    }

    private static bool Start(out int error) => Bootstrap.TryInitialize(
        Microsoft.WindowsAppSDK.Release.MajorMinor, Microsoft.WindowsAppSDK.Release.VersionTag,
        new PackageVersion(Microsoft.WindowsAppSDK.Runtime.Version.UInt64), Bootstrap.InitializeOptions.None, out error);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int MessageBoxW(nint owner, string message, string title, uint flags);
}
