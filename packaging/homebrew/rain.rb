class Rain < Formula
  desc "Native systems language with MVS memory safety, BoC concurrency, and VOPR simulation"
  homepage "https://robertguss.github.io/rain/"
  url "https://github.com/robertguss/rain/archive/refs/tags/v0.13.0.tar.gz"
  sha256 "9803211064de1d2fb3fe8a3579e05c39acfcc9633af8d52fc46ad208a1b1949b"
  head "https://github.com/robertguss/rain.git", branch: "main"

  on_linux do
    depends_on "llvm"
  end

  def install
    cc = OS.mac? ? ENV.cc : Formula["llvm"].opt_bin/"clang"
    system "sh", "scripts/bootstrap.sh", "--prefix", prefix, "--cc", cc
    if OS.linux?
      (libexec/"bin").install bin/"rain"
      (bin/"rain").write <<~SH
        #!/bin/sh
        export RAIN_CC="${RAIN_CC:-#{cc}}"
        exec "#{libexec}/bin/rain" "$@"
      SH
      chmod 0755, bin/"rain"
    end
  end

  test do
    assert_empty Dir.glob("#{prefix}/**/*.py")
    ENV["RAIN_CACHE_DIR"] = (testpath/"cache").to_s
    if build.head?
      assert_match(/rain 0\.\d+\.\d+/, shell_output("#{bin}/rain version"))
    else
      assert_match "rain #{version} (", shell_output("#{bin}/rain version")
    end
    system "#{bin}/rain", "new", "smoke"
    cd "smoke" do
      system "#{bin}/rain", "check"
      system "#{bin}/rain", "test"
      assert_equal "42\n", shell_output("#{bin}/rain run")
      system "#{bin}/rain", "format", "--check", "--forbid-comments"
      assert_match "add_bounded", shell_output("#{bin}/rain doc src/main.rain")
      assert_match "stringify", shell_output("#{bin}/rain doc std.Json")
    end
  end
end
