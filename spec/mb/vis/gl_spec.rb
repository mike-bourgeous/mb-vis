# frozen_string_literal: true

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
