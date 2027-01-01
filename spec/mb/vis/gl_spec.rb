# frozen_string_literal: true

require 'timeout'

RSpec.describe(MB::Vis::GL) do
  # Use xvfb-run to run this without a display
  context 'with a display', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    after { described_class.close }

    it 'can swap buffers after opening a window' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      expect(described_class.swap).to be_an(Integer)
    end

    it 'keeps the window open if there is no request to close it' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      expect(described_class.poll).to be(true)
    end

    it 'can display visualizations from a pipe' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      path = MB::Vis::FastGL.vis_init
      File.write(path, File.read('spec/vis_testcases/polar_grid.txt'))
      MB::Vis::FastGL.vis_draw

      expect { MB::Vis::FastGL.vis_cleanup }.to change { File.exist?(path) }.from(true).to(false)
    end

    it 'can reopen a window after closing it' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      described_class.close
      expect { described_class.open('mb-vis spec', width: 320, height: 240) }.not_to raise_error
    end

    it 'raises an error if another thread uses the window' do
      described_class.open('mb-vis spec', width: 320, height: 240)
      thread = Thread.new { described_class.swap }
      thread.report_on_exception = false
      expect { thread.join }.to raise_error(ThreadError, /thread that opened it/)
    end
  end

  describe '.start', skip: ENV['DISPLAY'].to_s.empty? && 'DISPLAY is not set' do
    let(:path) { described_class.start('mb-vis spec', width: 320, height: 240) }

    after { described_class.stop }

    it 'reads the pipe in another thread' do
      # This is bigger than the pipe's buffer, so this waits for a reader
      expect { Timeout.timeout(5) { File.write(path, "# comment\n" * 20_000) } }.not_to raise_error
    end

    it 'deletes the pipe when stopped' do
      path
      expect { described_class.stop }.to change { File.exist?(path) }.from(true).to(false)
    end

    it 'closes the window when stopped' do
      path
      expect { described_class.stop }.to change(MB::Vis::FastGL, :open?).from(true).to(false)
    end

    it 'can stop while waiting for a locked frame' do
      File.write(path, "LOCK_FRAMES\n")
      sleep 0.2
      expect { Timeout.timeout(2) { described_class.stop } }.not_to raise_error
    end

    it 'raises an error if the window could not be opened' do
      expect { described_class.start('mb-vis spec', width: nil) }.to raise_error(TypeError)
    end

    it 'raises an error if it was already started' do
      path
      expect { described_class.start }.to raise_error(/already started/)
    end
  end

  describe '.close' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.close }.to raise_error(/not yet/)
    end
  end

  describe '.poll' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.poll }.to raise_error(/not initialized/)
    end
  end

  describe '.swap' do
    it 'raises an error if the window does not yet exist' do
      expect { described_class.swap }.to raise_error(/not initialized/)
    end
  end
end
