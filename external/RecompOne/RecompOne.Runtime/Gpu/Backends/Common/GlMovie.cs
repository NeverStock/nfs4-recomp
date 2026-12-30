using Silk.NET.OpenGL;

namespace RecompOne.Runtime.Hle;

public sealed partial class GlCore
{
    private uint _movieTexture;
    private int _movieWidth, _movieHeight;
    private bool _movieFrameReady;

    public unsafe void SetMovieFrame(int width, int height, ReadOnlySpan<byte> rgb)
    {
        _movieFrameReady = width > 0 && height > 0;
        if (!_movieFrameReady) return;

        _gl.ActiveTexture(TextureUnit.Texture0);
        if (_movieTexture == 0)
        {
            _movieTexture = _gl.GenTexture();
            _gl.BindTexture(TextureTarget.Texture2D, _movieTexture);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMinFilter, (int)GLEnum.Linear);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureMagFilter, (int)GLEnum.Linear);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapS, (int)GLEnum.ClampToEdge);
            _gl.TexParameter(TextureTarget.Texture2D, TextureParameterName.TextureWrapT, (int)GLEnum.ClampToEdge);
        }
        else _gl.BindTexture(TextureTarget.Texture2D, _movieTexture);

        int originalAlignment = _gl.GetInteger(GLEnum.UnpackAlignment);
        _gl.PixelStore(PixelStoreParameter.UnpackAlignment, 1);
        fixed (byte* pixels = rgb)
        {
            if (width != _movieWidth || height != _movieHeight)
            {
                _gl.TexImage2D(TextureTarget.Texture2D, 0, InternalFormat.Rgb8, (uint)width, (uint)height,
                    0, PixelFormat.Rgb, PixelType.UnsignedByte, pixels);
                _movieWidth = width;
                _movieHeight = height;
            }
            else
                _gl.TexSubImage2D(TextureTarget.Texture2D, 0, 0, 0, (uint)width, (uint)height,
                    PixelFormat.Rgb, PixelType.UnsignedByte, pixels);
        }
        _gl.PixelStore(PixelStoreParameter.UnpackAlignment, originalAlignment);
    }
}
